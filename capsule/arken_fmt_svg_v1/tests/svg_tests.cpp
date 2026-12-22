#include "arken_fmt_svg_v1/svg.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
namespace svg = arken::fmt::svg;
namespace registry = arken::file_conversion::v1::registry;
using svg::Error;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
std::span<const std::byte> View(std::string_view s) { return std::as_bytes(std::span(s.data(), s.size())); }
svg::DecodeResult Render(std::string_view s, const svg::Options& options = {}, const svg::Limits& limits = {}) { return svg::Decode(View(s), options, limits); }
std::uint32_t Pixel(const svg::DecodeResult& r, std::uint32_t x, std::uint32_t y) {
    const auto* p = &r.image.rgba8.at((std::size_t(y) * r.image.width + x) * 4);
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3];
}
void Fails(std::string_view text, Error error, const std::string& what, const svg::Options& options = {}, const svg::Limits& limits = {}) {
    const auto r = Render(text, options, limits);
    Check(r.error == error && r.image.rgba8.empty(), what + ": got " + std::string(svg::ErrorCode(r.error)));
}
std::string Hex(std::uint32_t v) { char b[16]; std::snprintf(b, sizeof b, "%08x", v); return b; }
void Expect(const svg::DecodeResult& r, std::uint32_t x, std::uint32_t y, std::uint32_t rgba, const std::string& what) {
    Check(bool(r), what + ": " + std::string(svg::ErrorCode(r.error)));
    const auto got = Pixel(r, x, y);
    Check(got == rgba, what + ": pixel " + std::to_string(x) + "," + std::to_string(y) + " is " + Hex(got) + ", expected " + Hex(rgba));
}
void Near(const svg::DecodeResult& r, std::uint32_t x, std::uint32_t y, std::uint32_t rgba, int tolerance, const std::string& what) {
    Check(bool(r), what + ": " + std::string(svg::ErrorCode(r.error)));
    const auto got = Pixel(r, x, y);
    for (int shift = 0; shift < 32; shift += 8)
        Check(std::abs(int((got >> shift) & 255) - int((rgba >> shift) & 255)) <= tolerance, what + ": got " + Hex(got) + ", expected about " + Hex(rgba));
}
constexpr std::string_view ns = "xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\"";
std::string Doc(std::string_view body, std::string_view size = "width=\"20\" height=\"20\"") {
    return "<svg " + std::string(ns) + " " + std::string(size) + ">" + std::string(body) + "</svg>";
}
constexpr std::uint32_t red = 0xff0000ff, green = 0x008000ff, blue = 0x0000ffff, lime = 0x00ff00ff, black = 0x000000ff, clear = 0;

void Shapes() {
    auto r = Render(Doc("<rect x='5' y='5' width='10' height='10' fill='red'/>"));
    Check(r.image.width == 20 && r.image.height == 20 && r.elements == 2, "wrong size");
    unsigned set = 0;
    for (std::uint32_t y = 0; y < 20; ++y)
        for (std::uint32_t x = 0; x < 20; ++x) {
            const bool inside = x >= 5 && x < 15 && y >= 5 && y < 15;
            Expect(r, x, y, inside ? red : clear, "rect");
            set += inside;
        }
    Check(set == 100, "rect area");
    // Half coverage and half opacity: straight alpha keeps the colour.
    r = Render(Doc("<rect x='2.5' y='0' width='5' height='20' fill='#00ff00'/>"));
    Near(r, 2, 3, 0x00ff0080, 1, "edge coverage");
    Expect(r, 3, 3, lime, "edge interior");
    Near(Render(Doc("<rect width='20' height='20' fill='#c86432' opacity='.5'/>")), 4, 4, 0xc8643280, 2, "straight alpha");
    Expect(Render(Doc("<path d='M0 0H20V20H0Z M5 5H15V15H5Z' fill-rule='evenodd' fill='blue'/>")), 10, 10, clear, "evenodd hole");
    Expect(Render(Doc("<path d='M0 0H20V20H0Z M5 5H15V15H5Z' fill='blue'/>")), 10, 10, blue, "nonzero fill");
    Expect(Render(Doc("<line x1='0' y1='10' x2='20' y2='10' stroke='red' stroke-width='4'/>")), 10, 9, red, "stroke");
    Expect(Render(Doc("<line x1='0' y1='10' x2='20' y2='10' stroke='red' stroke-width='4' stroke-dasharray='5'/>")), 7, 9, clear, "dash gap");
    Expect(Render(Doc("<circle cx='10' cy='10' r='8' fill='green'/>")), 10, 10, green, "circle");
    Expect(Render(Doc("<circle cx='10' cy='10' r='8' fill='green'/>")), 1, 1, clear, "circle corner");
    Expect(Render(Doc("<ellipse cx='10' cy='10' rx='9' ry='4' fill='green'/>")), 10, 4, clear, "ellipse");
    Expect(Render(Doc("<polygon points='0,0 20,0 20,20 0,20' fill='green'/>")), 19, 19, green, "polygon");
    Expect(Render(Doc("<polyline points='0 10 20 10' fill='none' stroke='blue' stroke-width='2'/>")), 3, 9, blue, "polyline");
    // Strokes follow non-uniform transforms: 2 wide vertically, 8 wide horizontally.
    auto stroke = Render(Doc("<rect x='2' y='4' width='6' height='12' fill='none' stroke='red' stroke-width='2' transform='scale(2 1)'/>"));
    Expect(stroke, 3, 10, red, "scaled stroke");
    Expect(stroke, 7, 10, clear, "scaled stroke inside");
    Expect(stroke, 10, 4, red, "scaled stroke top");
    Expect(stroke, 10, 6, clear, "scaled stroke below top");
    // Circles start at the right and run clockwise; a missing radius follows the other one.
    stroke = Render(Doc("<circle cx='10' cy='10' r='8' fill='none' stroke='red' stroke-width='4' stroke-dasharray='12 100'/>"));
    Expect(stroke, 17, 12, red, "circle dash start");
    Expect(stroke, 17, 7, clear, "circle dash end");
    Expect(Render(Doc("<ellipse cx='10' cy='10' rx='8' fill='red'/>")), 10, 4, red, "automatic radius");
    Expect(Render(Doc("<rect width='20' height='20' rx='0' ry='9' fill='red'/>")), 0, 0, red, "zero radius");
    Expect(Render(Doc("<g transform='translate(10 0) scale(2)'><rect width='5' height='5' fill='red'/></g>")), 19, 9, red, "transform");
}
void PaintServersAndMasks() {
    auto r = Render(Doc("<linearGradient id='a'><stop offset='0' stop-color='black'/><stop offset='1' stop-color='white'/></linearGradient><rect width='20' height='20' fill='url(#a)'/>"));
    Near(r, 0, 5, 0x060606ff, 3, "gradient start");
    Near(r, 10, 5, 0x868686ff, 3, "gradient middle");
    Near(Render(Doc("<linearGradient id='a'><stop stop-color='white'/><stop offset='1' stop-color='white' stop-opacity='0'/></linearGradient><rect width='20' height='20' fill='url(#a)'/>")), 14, 5, 0xffffff46, 4, "fade keeps its colour");
    Near(Render(Doc("<linearGradient id='a'><stop stop-color='white'/><stop offset='1' stop-color='black' stop-opacity='0'/></linearGradient><rect width='20' height='20' fill='url(#a)'/>")), 10, 5, 0x79797979, 6, "straight-alpha interpolation");
    Near(Render(Doc("<radialGradient id='a'><stop stop-color='red'/><stop offset='1' stop-color='blue'/></radialGradient><rect width='20' height='20' fill='url(#a)'/>")), 0, 0, blue, 1, "radial gradient outside");
    Expect(Render(Doc("<defs><linearGradient id='b'><stop stop-color='red'/></linearGradient><linearGradient id='a' xlink:href='#b'/></defs><rect width='20' height='20' fill='url(#a)'/>")), 5, 5, red, "gradient href");
    r = Render(Doc("<pattern id='p' width='4' height='4' patternUnits='userSpaceOnUse'><rect width='2' height='4' fill='red'/></pattern><rect width='20' height='20' fill='url(#p)'/>"));
    Expect(r, 0, 0, red, "pattern");
    Expect(r, 2, 0, clear, "pattern gap");
    Expect(r, 8, 9, red, "pattern repeat");
    Expect(Render(Doc("<clipPath id='c'><rect width='10' height='20'/></clipPath><rect width='20' height='20' fill='red' clip-path='url(#c)'/>")), 12, 5, clear, "clip path");
    r = Render(Doc("<mask id='m'><rect width='10' height='20' fill='white'/></mask><rect width='20' height='20' fill='red' mask='url(#m)'/>"));
    Expect(r, 5, 5, red, "mask inside");
    Expect(r, 12, 5, clear, "mask outside");
    r = Render(Doc("<marker id='m' markerWidth='4' markerHeight='4' markerUnits='userSpaceOnUse' refX='2' refY='2'><rect width='4' height='4' fill='red'/></marker><path d='M2 10H18' stroke='none' style='marker:url(#m)'/>"));
    Expect(r, 2, 10, red, "marker shorthand");
    Expect(Render(Doc("<defs><g id='g'><rect width='4' height='4' fill='red'/></g></defs><use href='#g' x='10' y='10'/>")), 11, 11, red, "use");
    Expect(Render(Doc("<symbol id='s' viewBox='0 0 1 1'><rect width='1' height='1' fill='red'/></symbol><use xlink:href='#s' width='20' height='20'/>")), 18, 18, red, "symbol");
    Expect(Render(Doc("<svg x='10' width='10' height='20' viewBox='0 0 1 2'><rect width='1' height='2' fill='red'/></svg>")), 15, 15, red, "nested svg");
}
void WideStrokesAndSharedStops() {
    // A stroke wider than the shape covers its centre.
    for (const std::string_view join : {"miter", "round", "bevel"})
        for (const std::string_view path : {"M6 14H14L10 7z", "M14 14H6L10 7z", "M7 7H13V13H7z"}) {
            const auto r = Render(Doc("<path fill='none' stroke='red' stroke-width='6.5' stroke-linejoin='" + std::string(join) + "' d='" + std::string(path) + "'/>"));
            for (const std::uint32_t x : {8u, 9u, 10u, 11u}) for (const std::uint32_t y : {9u, 10u, 11u, 12u}) Near(r, x, y, red, 6, "wide stroke " + std::string(join) + " " + std::string(path));
        }
    Expect(Render(Doc("<path fill='none' stroke='red' stroke-width='2' d='M2 2H18V18H2z'/>")), 10, 10, clear, "narrow stroke");
    // Two stops at offset 1: beyond the gradient only the last one counts.
    const std::string stops = "<stop offset='.5' stop-color='red'/><stop offset='1' stop-color='red'/><stop offset='1' stop-color='blue'/>";
    const auto linear = Render(Doc("<linearGradient id='a' x2='.5'>" + stops + "</linearGradient><rect width='20' height='20' fill='url(#a)'/>"));
    Expect(linear, 8, 5, red, "before shared stops");
    Expect(linear, 15, 5, blue, "after shared stops");
    Expect(Render(Doc("<radialGradient id='a' r='.25'>" + stops + "</radialGradient><rect width='20' height='20' fill='url(#a)'/>")), 1, 1, blue, "after shared radial stops");
}
void Css() {
    const auto check = [](std::string_view style, std::string_view body, std::uint32_t colour, const std::string& what) {
        const auto r = Render(Doc("<style>" + std::string(style) + "</style>" + std::string(body)));
        Expect(r, 5, 5, colour, what);
        return r;
    };
    const std::string rect = "<rect class='a b' id='r' width='20' height='20'/>";
    check(".a{fill:red}", rect, red, "class selector");
    check("#r{fill:red}.a{fill:blue}", rect, red, "specificity");
    check("rect{fill:red !important}#r{fill:blue}", rect, red, "important");
    check("/* c */ .x{} .y{;} .a{ fill : red ; } ", rect, red, "empty rules before a rule");
    check(".a:hover{fill:blue} a:hover, .b{fill:red}", rect, red, "unsupported selectors are skipped");
    check("@import url(http://example.invalid/x.css); .a{fill:red}", rect, red, "import");
    check("@media print{.a{fill:blue}} @media screen{.a{fill:red}}", rect, red, "media");
    check("svg > rect.a[id=r]{fill:red}", rect, red, "combinators");
    check("rect:first-of-type{fill:red}", "<g/>" + rect, red, "first-of-type after another type");
    check("rect:last-of-type{fill:red}", rect + "<g/>", red, "last-of-type before another type");
    check("<![CDATA[ svg>rect{fill:rgb(255 0 0 / 100%)} ]]>", rect, red, "cdata and colour syntax");
    check(".a{fill:red}/*", rect, red, "unterminated comment");
    check("x/*", rect, black, "short unterminated comment");
    auto r = check("@import 'a.css'; .a{fill:red;mix-blend-mode:multiply;filter:url(#f)} b:before{fill:red}", rect, red, "counted");
    Check(r.omissions.externalReferences == 1 && r.omissions.cssProperties == 1 && r.omissions.filters == 1 && r.omissions.cssRules == 1, "css omissions");
    Expect(Render(Doc("<rect width='20' height='20' style=';;fill:RED;bad;stroke:none'/>")), 5, 5, red, "inline style");
    Expect(Render(Doc("<g color='red'><rect width='20' height='20' style='fill:currentcolor'/></g>")), 5, 5, red, "currentColor");
}
void Sizes() {
    const auto size = [](std::string_view attributes, std::uint32_t w, std::uint32_t h, const svg::Options& options = {}) {
        const auto r = Render(Doc("<rect width='1000' height='1000' fill='red'/>", attributes), options);
        Check(bool(r), "size " + std::string(attributes) + ": " + std::string(svg::ErrorCode(r.error)));
        Check(r.image.width == w && r.image.height == h, "size " + std::string(attributes) + " gave " + std::to_string(r.image.width) + "x" + std::to_string(r.image.height));
        Check(Pixel(r, 0, 0) == red && Pixel(r, w - 1, h - 1) == red, "size " + std::string(attributes) + " content");
    };
    size("width='30' height='40'", 30, 40);
    size("width='30px' height='40px'", 30, 40);
    size("width='1in' height='2.54cm'", 96, 96);
    size("width='25.4mm' height='72pt'", 96, 96);
    size("width='1pc' height='2em'", 16, 32);
    size("viewBox='0 0 30 40'", 30, 40);
    size("viewBox='0,0,30,40' width='60'", 60, 80);
    size("viewBox='0 0 30 40' height='20'", 15, 20);
    size("viewBox='0 0 30 40' width='100%' height='100%'", 30, 40);
    size("viewBox='0 0 30 40' width='50%' height='50%'", 15, 20);
    size("viewBox='0 0 30 40' style='width:60px;height:80px'", 60, 80);
    svg::Options options;
    options.scale = 2;
    size("width='30' height='40'", 60, 80, options);
    options = {}; options.width = 60;
    size("width='30' height='40'", 60, 80, options);
    options = {}; options.height = 20;
    size("width='30' height='40'", 15, 20, options);
    options = {}; options.width = 7; options.height = 9;
    size("width='30' height='40'", 7, 9, options);
    Fails(Doc("", ""), Error::missing_size, "no size");
    Fails(Doc("", "width='100%' height='100%'"), Error::missing_size, "percentages without viewBox");
    Fails(Doc("", "width='10'"), Error::missing_size, "width only");
    Fails(Doc("", "width='0' height='10'"), Error::invalid_size, "zero width");
    Fails(Doc("", "width='-1' height='10'"), Error::invalid_size, "negative width");
    Fails(Doc("", "width='nan' height='10'"), Error::invalid_size, "nan width");
    Fails(Doc("", "width='1e999' height='10'"), Error::invalid_size, "infinite width");
    Fails(Doc("", "viewBox='0 0 10'"), Error::invalid_size, "short viewBox");
    Fails(Doc("", "viewBox='0 0 0 0'"), Error::missing_size, "empty viewBox");
    Check(bool(Render(Doc("", "width='8192' height='1'"))), "maximum width rejected");
    Fails(Doc("", "width='8193' height='1'"), Error::dimension_limit, "dimension limit");
    Fails(Doc("", "width='8192' height='4097'"), Error::pixel_limit, "pixel limit");
    svg::Limits limits; limits.maximumPixels = 100;
    Check(bool(Render(Doc("", "width='10' height='10'"), {}, limits)), "pixel boundary");
    Fails(Doc("", "width='10' height='11'"), Error::pixel_limit, "pixel boundary + 1", {}, limits);
    options = {}; options.scale = 16.5; Fails(Doc(""), Error::invalid_options, "scale", options);
    options = {}; options.scale = 2; options.width = 5; Fails(Doc(""), Error::invalid_options, "scale and width", options);
    options = {}; options.background = 0x102030;
    auto r = Render(Doc("<rect width='10' height='20' fill='#fff' fill-opacity='.5'/>"), options);
    Expect(r, 15, 5, 0x102030ff, "background");
    Near(r, 5, 5, 0x888f98ff, 2, "blend over background");
    for (std::size_t i = 3; i < r.image.rgba8.size(); i += 4) Check(r.image.rgba8[i] == 255, "background must be opaque");
}
constexpr std::string_view png2x1 = // red, blue
    "iVBORw0KGgoAAAANSUhEUgAAAAIAAAABCAIAAAB7QOjdAAAADUlEQVR4nGP4zwAE/wEHAAH/4iOeWQAAAABJRU5ErkJggg==";
void SwitchTextAndOmissions() {
    auto r = Render(Doc("<text>hello</text><g><text x='1'>a<tspan>b</tspan></text></g><rect width='20' height='20' fill='red'/>"));
    Expect(r, 5, 5, red, "text");
    Check(r.omissions.textElements == 2, "text count");
    r = Render(Doc("<switch><foreignObject requiredExtensions='x'><p/></foreignObject><g><rect width='20' height='20' fill='red'/></g><rect width='20' height='20'/></switch>"));
    Expect(r, 5, 5, red, "switch fallback");
    Check(r.omissions.conditional == 2, "switch count");
    r = Render(Doc("<switch><rect systemLanguage='de' width='20' height='20'/><rect systemLanguage='fr, en-GB' width='20' height='20' fill='red'/></switch>"));
    Expect(r, 5, 5, red, "switch language");
    r = Render(Doc("<script>1&lt;2</script><animate/><foreignObject/><blink/><x:y xmlns:x='urn:x'><rect width='20' height='20'/></x:y><rect width='9' height='9' filter='url(#f)'/>"));
    Check(r && r.omissions.scripts == 1 && r.omissions.animations == 1 && r.omissions.foreignObjects == 1 && r.omissions.unsupportedElements == 1
        && r.omissions.foreignElements == 1 && r.omissions.filters == 1, "omission counts");
    Expect(r, 15, 15, clear, "foreign namespace content must not render");
    // External references of every kind are blocked and counted.
    r = Render("<?xml-stylesheet href='a.css'?>" + Doc("<image width='20' height='20' href='file:///etc/passwd'/><image width='20' height='20' xlink:href='/etc/hostname'/>"
        "<use href='other.svg#a'/><rect width='20' height='20' fill='url(http://example.invalid/#a) red'/><g mask='url(x.svg#m)'/>"));
    Expect(r, 5, 5, red, "external paint fallback");
    Check(r.omissions.externalReferences == 6 && r.omissions.images == 2, "external references " + std::to_string(r.omissions.externalReferences));
    const auto image = [](std::string_view href) { return Doc("<image width='20' height='10' preserveAspectRatio='none' href='" + std::string(href) + "'/>"); };
    r = Render(image("data:image/png;base64," + std::string(png2x1)));
    Expect(r, 1, 5, red, "embedded png left");
    Expect(r, 18, 5, blue, "embedded png right");
    Check(r.embeddedImages == 1 && r.omissions.images == 0, "embedded image count");
    for (const std::string_view bad : {"data:image/png;base64,AAAA", "data:image/svg+xml;utf8,x", "data:image/png;base64,!!!!", "data:", ""}) {
        r = Render(image(bad));
        Check(r && r.omissions.images == 1 && r.embeddedImages == 0, "undecodable image " + std::string(bad));
    }
}
std::string Utf16(std::string_view s, bool big) {
    std::string out = big ? "\xfe\xff" : "\xff\xfe";
    for (const char c : s) { if (big) out.push_back('\0'); out.push_back(c); if (!big) out.push_back('\0'); }
    return out;
}
void Xml() {
    const auto good = Doc("<rect width='20' height='20' fill='red'/>");
    Expect(Render("\xef\xbb\xbf<?xml version='1.0' encoding='UTF-8'?>\n<!-- x --><!DOCTYPE svg PUBLIC \"-//W3C//DTD SVG 1.1//EN\" \"http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd\">\n" + good + "\n<!-- end -->\n"), 5, 5, red, "prolog");
    Expect(Render("<s:svg xmlns:s='http://www.w3.org/2000/svg' width='20' height='20'><s:rect width='20' height='20' fill='red'/></s:svg>"), 5, 5, red, "prefixed namespace");
    Expect(Render("<svg width='20' height='20'><rect width='20' height='20' fill='red'/></svg>"), 5, 5, red, "no namespace");
    Expect(Render(Utf16(good, false)), 5, 5, red, "utf-16le");
    Expect(Render(Utf16(good, true)), 5, 5, red, "utf-16be");
    Expect(Render("<?xml version='1.0' encoding='ISO-8859-1'?>" + Doc("<rect id='\xe9' width='20' height='20' fill='red'/>")), 5, 5, red, "latin-1");
    Expect(Render(Doc("<rect width='20' height='20' fill='&#114;e&#x64;'/>")), 5, 5, red, "character references");
    Fails("<?xml version='1.0' encoding='Shift_JIS'?>" + Doc("<rect id='\x83\x41'/>"), Error::unsupported_encoding, "encoding");
    Fails(Doc("<rect id='\xe9'/>"), Error::invalid_encoding, "bad utf-8");
    Fails("<!DOCTYPE svg [<!ENTITY a 'b'>]>" + good, Error::dtd_internal_subset, "internal subset");
    Fails(Doc("<rect id='&nbsp;'/>"), Error::undefined_entity, "undefined entity");
    Fails(Doc("&lol;"), Error::undefined_entity, "undefined entity in text");
    Fails(Doc("&#xd800;"), Error::malformed_xml, "surrogate reference");
    Fails(Doc("<g>") , Error::malformed_xml, "mismatched tags");
    Fails(Doc("<g a='1' a='2'/>"), Error::malformed_xml, "duplicate attribute");
    Fails(Doc("<g a=1/>"), Error::malformed_xml, "unquoted attribute");
    Fails(Doc("<g a='<'/>"), Error::malformed_xml, "less-than in attribute");
    Fails(good + good, Error::malformed_xml, "two roots");
    Fails(good + "x", Error::malformed_xml, "trailing text");
    Fails("<html><svg/></html>", Error::not_svg, "html");
    Fails("<svg xmlns='urn:x' width='1' height='1'/>", Error::not_svg, "wrong namespace");
    Fails("hello", Error::not_svg, "text");
    Fails("", Error::truncated, "empty");
}
std::string Repeat(std::string_view s, std::size_t n) { std::string out; while (n--) out.append(s); return out; }
void LimitsAndBombs() {
    svg::Limits limits; limits.maximumElements = 3;
    Check(bool(Render(Doc("<g/><g/>"), {}, limits)), "element boundary");
    Fails(Doc("<g/><g/><g/>"), Error::element_limit, "element boundary + 1", {}, limits);
    limits = {};
    Check(bool(Render(Doc(Repeat("<g>", 255) + Repeat("</g>", 255)))), "depth boundary");
    Fails(Doc(Repeat("<g>", 256) + Repeat("</g>", 256)), Error::depth_limit, "depth boundary + 1");
    Fails(Doc(Repeat("<x>", 100000) + Repeat("</x>", 100000)), Error::depth_limit, "deep unknown elements");
    const auto good = Doc("<rect/>");
    limits.maximumXmlBytes = good.size();
    Check(bool(Render(good, {}, limits)), "xml boundary");
    limits.maximumXmlBytes = good.size() - 1;
    Fails(good, Error::source_limit, "xml boundary - 1", {}, limits);
    limits = {}; limits.maximumSourceBytes = good.size() - 1;
    Fails(good, Error::source_limit, "source boundary - 1", {}, limits);
    limits = {}; limits.maximumAttributes = 2;
    Fails(Doc("<g a='' b='' c=''/>", "width='1'"), Error::attribute_limit, "attributes", {}, limits);
    // <use> expansion: ten levels of ten copies.
    std::string bomb = "<g id='l0'><rect width='1' height='1'/></g>";
    for (int i = 1; i <= 10; ++i) bomb += "<g id='l" + std::to_string(i) + "'>" + Repeat("<use href='#l" + std::to_string(i - 1) + "'/>", 10) + "</g>";
    Fails(Doc("<defs>" + bomb + "</defs>"), Error::element_limit, "use bomb");
    // Cycles terminate.
    Check(bool(Render(Doc("<g id='a'><use href='#b'/></g><g id='b'><use href='#a'/></g><use id='c' href='#c'/>"))), "use cycle");
    Check(bool(Render(Doc("<mask id='a' mask='url(#b)'><rect width='9' height='9' mask='url(#a)'/></mask><mask id='b' mask='url(#a)'><rect width='9' height='9'/></mask><rect width='9' height='9' mask='url(#a)'/>"))), "mask cycle");
    Check(bool(Render(Doc("<clipPath id='a' clip-path='url(#b)'><rect width='9' height='9'/></clipPath><clipPath id='b' clip-path='url(#a)'><rect width='9' height='9'/></clipPath><rect width='9' height='9' clip-path='url(#a)'/>"))), "clip cycle");
    Check(bool(Render(Doc("<pattern id='a' width='1' height='1'><rect width='9' height='9' fill='url(#a)'/></pattern><rect width='9' height='9' fill='url(#a)'/>"))), "pattern cycle");
    Check(bool(Render(Doc("<linearGradient id='a' href='#b'/><linearGradient id='b' href='#a'/><rect width='9' height='9' fill='url(#a)'/>"))), "gradient cycle");
    // A chain of clip paths deeper than the budget is a typed failure, not a stack overflow.
    std::string chain;
    for (int i = 0; i < 20000; ++i) chain += "<clipPath id='c" + std::to_string(i) + "' clip-path='url(#c" + std::to_string(i + 1) + ")'><rect width='9' height='9'/></clipPath>";
    Fails(Doc(chain + "<rect width='9' height='9' clip-path='url(#c0)'/>"), Error::depth_limit, "clip chain");
    chain.clear();
    for (int i = 0; i < 20000; ++i) chain += "<g id='u" + std::to_string(i) + "'><use href='#u" + std::to_string(i + 1) + "'/></g>";
    Fails(Doc("<defs>" + chain + "</defs><use href='#u0'/>"), Error::depth_limit, "use chain");
    // Exponential masks run out of counted work.
    std::string masks;
    for (int i = 0; i < 12; ++i) masks += "<mask id='m" + std::to_string(i) + "'>" + Repeat("<rect width='20' height='20' fill='#fff' mask='url(#m" + std::to_string(i + 1) + ")'/>", 10) + "</mask>";
    limits = {}; limits.maximumWork = 100'000'000;
    Fails(Doc(masks + "<rect width='20' height='20' mask='url(#m0)'/>"), Error::render_limit, "mask bomb", {}, limits);
    Fails(Doc("<path d='M0 0H1e9' stroke='red' stroke-dasharray='.001'/>"), Error::render_limit, "dash bomb");
    // Scan conversion work is counted from the geometry, before it runs.
    Fails(Doc("<path stroke='red' stroke-width='30' d='M0 0" + Repeat("l300 2000-300-2000", 100000) + "'/>", "width='4000' height='4000'"), Error::render_limit, "dense strokes");
    limits = {}; limits.maximumWork = 5000;
    Check(bool(Render(Doc("<rect width='20' height='20'/>"), {}, limits)), "work budget too small for one shape");
    Fails(Doc(Repeat("<rect width='20' height='20'/>", 20)), Error::render_limit, "work budget", {}, limits);
    limits = {}; limits.maximumLayerBytes = 20 * 20 * 4 * 3;
    Fails(Doc(Repeat("<g opacity='.5'><rect width='20' height='20'/>", 4) + Repeat("</g>", 4)), Error::memory_limit, "layer memory", {}, limits);
    Fails(Doc("<style>" + Repeat("g,", 20000) + "g{" + Repeat("fill:red;", 20000) + "}</style>"), Error::memory_limit, "css product");
    // A long run of references is not a paint, and must not recurse.
    for (const std::string_view reference : {"url(a) ", "url(#a) "}) {
        const auto r = Render(Doc("<rect width='20' height='20' fill='" + Repeat(reference, 500000) + "red'/>"));
        Check(bool(r) && r.omissions.cssProperties == 1, "reference run");
    }
    Expect(Render(Doc("<rect width='20' height='20' fill='url(#none) red'/>")), 5, 5, red, "reference with a colour");
    // Namespace declarations in scope are bounded; repeated ones are free.
    std::string names;
    for (int i = 0; i < 300; ++i) names += " xmlns:n" + std::to_string(i) + "='x'";
    Fails(Doc("<g" + names + "/>"), Error::attribute_limit, "namespace declarations");
    Expect(Render(Doc(Repeat("<g xmlns='http://www.w3.org/2000/svg' xmlns:a='a' xmlns:b='b'>", 200) + "<rect width='20' height='20' fill='red'/>" + Repeat("</g>", 200))), 5, 5, red, "repeated namespaces");
    limits = {}; limits.maximumWork = 1'000'000'000;
    // Selector matching is counted for each condition, not only for each rule.
    Fails(Doc("<style>rect" + Repeat(":not(a)", 100000) + "{fill:red}</style>" + Repeat("<rect/>", 40000)), Error::render_limit, "pseudo-class product", {}, limits);
    Fails(Doc("<style>rect" + Repeat("[class*=\"b\"]", 100000) + "{fill:red}</style>" + Repeat("<rect class='" + Repeat("a", 500) + "b'/>", 1000)), Error::render_limit, "attribute selector product", {}, limits);
    // Paints that cost more for each pixel are charged for it.
    const std::string gradient = "<radialGradient id='a'><stop/><stop offset='1' stop-color='red'/></radialGradient>";
    Check(Render(Doc(gradient + "<rect width='1000' height='1000' fill='url(#a)'/>", "width='1000' height='1000'")).work > 5'000'000, "gradient work");
    Check(Render(Doc("<pattern id='a' width='.5' height='.5'><rect width='9' height='9'/></pattern><rect width='1000' height='1000' fill='url(#a)'/>", "width='1000' height='1000'")).work > 16'000'000, "pattern work");
    // The work of an embedded image is counted from its header before it is decoded: a 4096x4096
    // PNG without pixels, repeated.
    const std::string header = "<image width='9' height='9' href='data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAEAAAABAACAYAAADyoyQXAAAAAUlEQVR4duaE5gAAAABJRU5ErkJggg=='/>";
    Check(Render(Doc("<image width='9' height='9' href='data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAEAAAABAACAYAAADyoyQXAAAAAElEQVQ1rwYeAAAAAElFTkSuQmCC'/>")).omissions.images == 1, "empty image data chunk");
    limits = {}; limits.maximumWork = 1'000'000'000;
    Check(Render(Doc(header), {}, limits).omissions.images == 1, "undecodable image");
    Fails(Doc(Repeat(header, 10)), Error::render_limit, "image decode work", {}, limits);
    // Extreme but finite coordinates render.
    Expect(Render(Doc("<rect x='-1e30' y='-1e30' width='2e30' height='2e30' fill='red'/>")), 10, 10, red, "huge rect");
    Expect(Render(Doc("<path d='M-1e7 -1e7L1e7 -1e7L1e7 1e7L-1e7 1e7Z' fill='red'/>")), 10, 10, red, "huge path");
    Expect(Render(Doc("<circle cx='0' cy='0' r='1e6' fill='red'/>")), 10, 10, red, "huge circle");
    Near(Render(Doc("<circle cx='100010' cy='10' r='100000' fill='red'/>")), 15, 10, red, 0, "partly visible huge circle");
    Expect(Render(Doc("<circle cx='100010' cy='10' r='100000' fill='red'/>")), 5, 10, clear, "outside huge circle");
    Expect(Render(Doc("<path d='M-1e8 10H1e8' stroke='red' stroke-width='4'/>")), 10, 10, red, "huge line");
    for (const std::string_view odd : {"<path d='M1e38 1e38l1e38 1e38 1e38 1e38C1e38 0 0 1e38 1e38 1e38' stroke='red' stroke-width='1e38'/>",
             "<rect width='9' height='9' transform='scale(0)' stroke='red'/>", "<rect width='9' height='9' transform='matrix(1e38 1e38 1e38 1e38 1e38 1e38)' stroke='red' fill='url(#a)'/><linearGradient id='a'><stop/><stop offset='1'/></linearGradient>",
             "<path d='M0 0A1e-30 1e30 9 1 1 5 5' stroke='red' stroke-miterlimit='1e30'/>", "<g opacity='.5'><rect x='1e30' width='1e30' height='1e30'/></g>",
             "<radialGradient id='a' cx='1e30' r='1e-30' spreadMethod='repeat'><stop/><stop offset='1' stop-color='red'/></radialGradient><rect width='20' height='20' fill='url(#a)'/>",
             "<linearGradient id='a' x2='1e-9' spreadMethod='reflect' gradientUnits='userSpaceOnUse'><stop/><stop offset='1' stop-color='red'/></linearGradient><rect width='20' height='20' fill='url(#a)'/>",
             "<pattern id='a' width='1e-9' height='1e-9' patternTransform='rotate(3) scale(1e9)'><rect width='9' height='9'/></pattern><rect width='20' height='20' fill='url(#a)'/>"})
        Check(bool(Render(Doc(odd))), "odd geometry " + std::string(odd));
    Fails(Doc("<path d='M1e38 1e38l1e38 1e38 1e38 1e38C1e38 0 0 1e38 1e38 1e38' stroke='red' stroke-width='1e38' stroke-dasharray='1e30'/>"), Error::render_limit, "infinite dashes");
}
std::vector<std::byte> Sample(std::string_view format) {
    registry::Registry formats;
    arken_fmt_svg_register(formats);
    for (const auto& sample : formats.samples()) if (sample.format == format) return sample.bytes;
    throw std::runtime_error("sample missing");
}
// "<svg ...><rect .../></svg>" compressed by CPython 3.12 gzip.compress(mtime=0).
constexpr unsigned char gzipped[] = {0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xff, 0x75, 0x8c, 0x49, 0x0e, 0x80, 0x20, 0x0c, 0x00, 0xbf, 0xd2, 0x5b, 0x6f, 0x96, 0xe0, 0xcd, 0x00, 0x9f, 0x11, 0xa4, 0x24, 0xb8, 0x04, 0x1a, 0xeb, 0xf3, 0x5d, 0xee, 0xde, 0x26, 0x99, 0xc9, 0xb8, 0x7e, 0x66, 0xb8, 0xd6, 0xba, 0x75, 0x8f, 0x2c, 0x72, 0x4c, 0x44, 0xaa, 0x3a, 0xe8, 0x38, 0xec, 0x2d, 0x93, 0x35, 0xc6, 0xd0, 0x53, 0x20, 0x68, 0x89, 0xc2, 0x1e, 0xad, 0x41, 0xe0, 0x54, 0x32, 0xcb, 0xc7, 0xc1, 0xb5, 0x34, 0xcb, 0x8f, 0x84, 0xa5, 0xd4, 0xea, 0xb1, 0xa5, 0x88, 0x14, 0xdc, 0xbb, 0x09, 0x37, 0x40, 0xcd, 0x1f, 0xfe, 0x6e, 0x00, 0x00, 0x00};
void Gzip() {
    const auto real = std::as_bytes(std::span(gzipped));
    auto r = svg::Decode(real);
    Expect(r, 5, 5, red, "deflated svgz");
    Check(r.compressed, "compressed flag");
    for (const auto& source : {std::vector<std::byte>(real.begin(), real.end()), Sample("svgz")}) {
        for (std::size_t n = 1; n < source.size(); ++n) {
            const auto cut = svg::Decode(std::span(source).first(n));
            Check(!cut && cut.image.rgba8.empty(), "truncated svgz accepted at " + std::to_string(n));
        }
        for (std::size_t i = 0; i < source.size(); ++i) {
            auto bad = source;
            bad[i] ^= std::byte{0x40};
            // Time, operating system and padding bits carry no data; nothing else may pass.
            const auto changed = svg::Decode(bad);
            Check(!changed || changed.image.rgba8 == svg::Decode(source).image.rgba8, "corrupt svgz accepted at " + std::to_string(i));
        }
    }
    svg::Limits limits; limits.maximumXmlBytes = 16;
    Check(svg::Decode(real, {}, limits).error == Error::inflate_limit, "inflate limit");
    auto trailing = std::vector<std::byte>(real.begin(), real.end());
    trailing.insert(trailing.end(), 8, std::byte{0});
    Check(svg::Decode(trailing).error == Error::corrupt_gzip, "trailing bytes");
}
constexpr std::string_view busy =
    "<?xml version='1.0'?><svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 48 48'><style>.a{fill:#123;stroke:url(#g)}g>path:not(.b){opacity:.5}</style>"
    "<defs><linearGradient id='g' x2='50%'><stop offset='.1' stop-color='red'/><stop offset='90%' stop-color='#0f08'/></linearGradient>"
    "<radialGradient id='h' cx='30' cy='20' r='12' gradientUnits='userSpaceOnUse' spreadMethod='reflect'><stop/><stop offset='1' stop-color='hsl(120,50%,50%)'/></radialGradient>"
    "<pattern id='p' width='5' height='5' patternUnits='userSpaceOnUse' patternTransform='rotate(20)'><circle cx='2' cy='2' r='2'/></pattern>"
    "<mask id='m'><rect width='40' height='30' fill='#aaa'/></mask><clipPath id='c'><circle cx='20' cy='20' r='18'/><path d='M0 0h9v9z'/></clipPath>"
    "<marker id='k' orient='auto' markerWidth='3' markerHeight='3'><path d='M0 0L3 1.5 0 3z'/></marker></defs>"
    "<g clip-path='url(#c)'><path class='a' d='M3 3c10 0 5 20 20 5s4-3 9 9a5 6 30 1 0 4 4q1 2 3 4t5 5z' stroke-width='2' stroke-dasharray='3 1' marker-mid='url(#k)'/></g>"
    "<rect x='4' y='9' width='30' height='20' rx='4' fill='url(#h)' mask='url(#m)' transform='rotate(10 20 20)'/><polygon points='1,1 40,9 20,40' fill='url(#p)' stroke='red' stroke-linejoin='round'/>"
    "<use href='#q' x='3'/><g id='q' opacity='.7'><ellipse cx='30' cy='30' rx='9' ry='3'/></g></svg>";
void Sweeps() {
    const auto reference = Render(busy);
    Check(bool(reference), "busy document");
    Check(Render(busy).image.rgba8 == reference.image.rgba8, "not deterministic");
    for (std::size_t n = 0; n < busy.size(); ++n) {
        const auto r = Render(busy.substr(0, n));
        Check(!r && r.image.rgba8.empty(), "truncated document accepted at " + std::to_string(n));
    }
    std::uint32_t seed = 20260101;
    const auto next = [&seed] { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; };
    svg::Limits limits; limits.maximumPixels = 1u << 20; limits.maximumWork = 200'000'000; limits.maximumLayerBytes = 64u << 20;
    unsigned accepted = 0;
    constexpr std::string_view alphabet = "0123456789.-eE%#() ,'\"<>/=;:{}&MmLlHhVvCcSsQqTtAaZzurl";
    for (int i = 0; i < 4000; ++i) {
        std::string text(busy);
        const auto edits = 1 + next() % 4;
        for (unsigned k = 0; k < edits; ++k) {
            const auto at = next() % text.size();
            switch (next() % 4) {
                case 0: text[at] = alphabet[next() % alphabet.size()]; break;
                case 1: text.insert(at, 1, alphabet[next() % alphabet.size()]); break;
                case 2: text.erase(at, 1 + next() % 8); break;
                default: text[at] = char(next()); break;
            }
        }
        const auto r = Render(text, {}, limits);
        Check(r ? r.image.rgba8.size() == std::size_t(r.image.width) * r.image.height * 4 : r.image.rgba8.empty(), "mutation");
        accepted += bool(r);
    }
    Check(accepted > 200 && accepted < 4000, "mutation sweep is not exercising both outcomes");
}
void Registry() {
    registry::Registry formats;
    arken_fmt_svg_register(formats);
    // Raw RGBA sink so that the image route can be exercised without another capsule.
    registry::FormatInfo raw; raw.id = "raw"; raw.mediaType = "application/octet-stream";
    formats.addFormat(raw);
    registry::Encoder sink; sink.format = "raw"; sink.model = "image";
    sink.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded out;
        const auto& image = registry::ModelAs<arken::image::v1::Image>(model);
        for (const auto b : image.rgba8) out.bytes.push_back(std::byte{b});
        return out;
    };
    formats.addEncoder(sink);
    Check(formats.formatForFileName("A.SVG") == formats.format("svg") && formats.formatForFileName("a.svgz") == formats.format("svgz"), "extensions");
    Check(formats.samples().size() == 2, "samples");
    for (const auto& sample : formats.samples()) {
        const auto out = formats.convert(sample.format, "raw", sample.bytes);
        Check(bool(out) && out.bytes.size() == 64 && out.route == "decode:image:encode", "sample route " + sample.format);
        Check(out.bytes[0] == std::byte{255} && out.bytes[3] == std::byte{255} && std::abs(int(out.bytes[60]) - 127) <= 1 && std::abs(int(out.bytes[62]) - 128) <= 1 && out.bytes[63] == std::byte{255}, "sample pixels");
        for (const auto& info : {"svg", "svgz"}) Check(formats.format(info)->sniff(sample.bytes) == (sample.format == info), "sniff");
    }
    Check(!formats.format("svg")->sniff(View("<html><svg/></html>")) && !formats.format("svgz")->sniff(View("\x1f\x8b\x08")), "sniff false positive");
    Check(formats.format("svg")->sniff(View(busy)), "sniff");
    const auto& source = formats.samples()[0].bytes;
    const auto convert = [&](std::initializer_list<std::pair<std::string, std::string>> values, std::string_view from = "svg") {
        registry::Options options;
        for (const auto& [name, value] : values) options.set(name, value);
        return formats.convert(from, "raw", source, options);
    };
    Check(convert({{"scale", "2.5"}}).bytes.size() == 400 && convert({{"width", "8"}}).bytes.size() == 256
        && convert({{"width", "8"}, {"height", "1"}, {"background", "#ffffff"}}).bytes.size() == 32 && bool(convert({{"background", "transparent"}})), "options");
    for (const auto& [name, value] : {std::pair<std::string, std::string>{"scale", "0.05"}, {"scale", "17"}, {"scale", "x"}, {"scale", "nan"}, {"scale", "1e0"}, {"width", "0"}, {"width", "8193"},
             {"height", "-1"}, {"background", "red"}, {"background", "#12345"}, {"background", "#12345g"}, {"background", "#-12345"}, {"dpi", "9"}})
        Check(convert({{name, value}}).failure->code == "invalid_options", "bad option " + name + "=" + value);
    Check(convert({{"scale", "2"}, {"width", "8"}}).failure->code == "invalid_options", "scale with width");
    Check(convert({}, "svgz").failure->code == "not_gzip", "plain text as svgz");
    const auto text = formats.convert("svg", "raw", View(Doc("<text>x</text><rect width='20' height='20'/>")));
    Check(std::find(text.report.begin(), text.report.end(), std::pair<std::string, std::string>{"text_elements_unrendered", "1"}) != text.report.end(), "report");
    registry::Limits limits; limits.maximumModelBytes = 63;
    Check(formats.convert("svg", "raw", source, {}, limits).failure->code == "pixel_limit", "model limit");
}
// Corpus helper: --render in.svg out.rgba [width] writes "w h\n" and pixels, and prints the report.
int RenderFile(int argc, char** argv) {
    std::ifstream in(argv[2], std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), {});
    svg::Options options;
    if (argc > 4) options.width = std::uint32_t(std::stoul(argv[4]));
    const auto r = Render(bytes, options);
    const auto& o = r.omissions;
    std::printf("%s %u %u work=%llu text=%u foreign=%u scripts=%u anim=%u filters=%u unsup=%u cond=%u ext=%u images=%u rules=%u props=%u\n", std::string(svg::ErrorCode(r.error)).c_str(), r.image.width, r.image.height,
        static_cast<unsigned long long>(r.work), o.textElements, o.foreignObjects, o.scripts, o.animations, o.filters, o.unsupportedElements, o.conditional, o.externalReferences, o.images, o.cssRules, o.cssProperties);
    if (!r) return 2;
    std::ofstream out(argv[3], std::ios::binary);
    out << r.image.width << ' ' << r.image.height << '\n';
    out.write(reinterpret_cast<const char*>(r.image.rgba8.data()), std::streamsize(r.image.rgba8.size()));
    return 0;
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(svg::revision).c_str()); return 0; }
    if (argc >= 4 && !std::strcmp(argv[1], "--render")) return RenderFile(argc, argv);
    int failures = 0;
    const std::pair<const char*, void (*)()> groups[] = {{"shapes", Shapes}, {"paint", PaintServersAndMasks}, {"wide strokes", WideStrokesAndSharedStops}, {"css", Css}, {"sizes", Sizes},
        {"omissions", SwitchTextAndOmissions}, {"xml", Xml}, {"limits", LimitsAndBombs}, {"gzip", Gzip}, {"sweeps", Sweeps}, {"registry", Registry}};
    for (const auto& [name, run] : groups)
        try { run(); }
        catch (const std::exception& error) { std::fprintf(stderr, "FAILED %s: %s\n", name, error.what()); ++failures; }
    std::printf("SVG format checks passed: %u\n", checks);
    return failures ? 1 : 0;
}
