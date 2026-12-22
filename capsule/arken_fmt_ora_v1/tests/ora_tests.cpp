#include "arken_fmt_ora_v1/ora.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <utility>

namespace {
namespace ora = arken::fmt::ora;
namespace image = arken::image::v1;
namespace registry = arken::file_conversion::v1::registry;
using Buffer = std::vector<std::byte>;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
void Rejected(const ora::DecodeResult& result, std::string_view code, const std::string& what) {
    Check(!result, what + ": accepted");
    Check(result.failure->code == code, what + ": " + result.failure->code + " instead of " + std::string(code));
    Check(!result.failure->message.empty() && result.image.rgba8.empty() && !result.image.width, what + ": not an empty typed failure");
}

// ---- A ZIP writer that can also write what a reader must refuse. ----
Buffer Text(std::string_view text) {
    const auto* begin = reinterpret_cast<const std::byte*>(text.data());
    return {begin, begin + text.size()};
}
void Put(Buffer& out, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<std::byte>(value >> (8 * i) & 0xff));
}
void Set(Buffer& out, std::size_t at, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out[at + static_cast<std::size_t>(i)] = static_cast<std::byte>(value >> (8 * i) & 0xff);
}
std::uint32_t Crc(const Buffer& bytes) {
    auto c = 0xffffffffu;
    for (const auto b : bytes) {
        c ^= std::to_integer<std::uint32_t>(b);
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
    }
    return ~c;
}
struct Member {
    std::string name;
    Buffer data;
    unsigned method = 0, flags = 0;
    Buffer localExtra{}, centralExtra{};
};
struct Layout {
    std::size_t centralOffset = 0, endOffset = 0;
    std::vector<std::size_t> local, central;
};
Buffer Zip(const std::vector<Member>& members, Layout* layout = nullptr) {
    Buffer out, central;
    Layout made;
    for (const auto& member : members) {
        const auto offset = out.size(), record = central.size();
        made.local.push_back(offset);
        made.central.push_back(record);
        const auto fields = [&](Buffer& to) {
            Put(to, 20, 2);
            Put(to, member.flags, 2);
            Put(to, member.method, 2);
            Put(to, 0x00210000, 4);
            Put(to, Crc(member.data), 4);
            Put(to, member.data.size(), 4);
            Put(to, member.data.size(), 4);
            Put(to, member.name.size(), 2);
        };
        const auto name = Text(member.name);
        Put(out, 0x04034b50, 4);
        fields(out);
        Put(out, member.localExtra.size(), 2);
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), member.localExtra.begin(), member.localExtra.end());
        out.insert(out.end(), member.data.begin(), member.data.end());
        Put(central, 0x02014b50, 4);
        Put(central, 20, 2);
        fields(central);
        Put(central, member.centralExtra.size(), 2);
        Put(central, 0, 8); // comment length, volume, attributes
        Put(central, 0, 2);
        Put(central, offset, 4);
        central.insert(central.end(), name.begin(), name.end());
        central.insert(central.end(), member.centralExtra.begin(), member.centralExtra.end());
    }
    made.centralOffset = out.size();
    for (auto& at : made.central) at += made.centralOffset;
    out.insert(out.end(), central.begin(), central.end());
    made.endOffset = out.size();
    Put(out, 0x06054b50, 4);
    Put(out, 0, 4);
    Put(out, members.size(), 2);
    Put(out, members.size(), 2);
    Put(out, central.size(), 4);
    Put(out, made.centralOffset, 4);
    Put(out, 0, 2);
    if (layout) *layout = made;
    return out;
}
using Pixel = std::array<std::uint8_t, 4>;
Buffer Png(std::uint32_t width, std::uint32_t height, Pixel pixel) {
    std::vector<std::uint8_t> rgba;
    for (std::uint32_t i = 0; i < width * height; ++i) rgba.insert(rgba.end(), pixel.begin(), pixel.end());
    auto encoded = image::EncodePng(width, height, rgba);
    Check(bool(encoded), "fixture PNG");
    return encoded.bytes;
}
constexpr Pixel red{255, 0, 0, 255}, green{0, 255, 0, 255}, halfBlue{0, 0, 255, 128};
const Member oraType{"mimetype", Text("image/openraster")}, kraType{"mimetype", Text("application/x-krita")};
Member Stack(std::string_view text) { return {"stack.xml", Text(text)}; }
Member Doc(std::string_view attributes = "width=\"4\" height=\"4\"", std::string_view layers = "") {
    return {"maindoc.xml", Text("<!DOCTYPE DOC PUBLIC '-//KDE//DTD krita 2.0//EN' 'http://x/'><DOC><IMAGE " + std::string(attributes)
        + "><layers>" + std::string(layers) + "</layers></IMAGE></DOC>")};
}
const Member merged{"mergedimage.png", Png(4, 4, green)};
constexpr std::string_view oneLayer = "<image w='4' h='4'><stack><layer src='a.png'/></stack></image>";
Buffer Layers(std::string_view stack) {
    return Zip({oraType, Stack(stack), {"a.png", Png(2, 2, red)}, {"b.png", Png(4, 4, halfBlue)}});
}
Pixel At(const image::Image& picture, std::uint32_t x, std::uint32_t y) {
    const auto* p = picture.rgba8.data() + (std::size_t{y} * picture.width + x) * 4;
    return {p[0], p[1], p[2], p[3]};
}
std::string Wrap(std::string_view content) { return "<image w='4' h='4'><stack>" + std::string(content) + "</stack></image>"; }

void MergedImage() {
    const auto file = Zip({oraType, Stack(oneLayer), {"a.png", Png(2, 2, red)}, merged, {"Thumbnails/thumbnail.png", Png(1, 1, red)}});
    const auto result = ora::DecodeOra(file);
    Check(bool(result) && result.source == ora::Source::mergedImage && At(result.image, 0, 0) == green, "merged image");
    Check(result.canvasWidth == 4 && result.canvasHeight == 4 && result.layers == 1 && result.groups == 0 && result.members == 5 && result.membersRead == 3,
          "merged image counts");
    const auto composited = ora::CompositeOra(file);
    Check(bool(composited) && composited.source == ora::Source::layers && At(composited.image, 0, 0) == red
              && At(composited.image, 2, 0) == Pixel{0, 0, 0, 0}, "explicit compositing");
    // A blending mode, unknown element or missing layer does not matter while there is a flattened image.
    Check(bool(ora::DecodeOra(Zip({oraType, Stack(Wrap("<layer composite-op='svg:multiply'/><filter/><x:y/>")), merged}))), "merged image wins");
    // Not a picture of the canvas (MyPaint tests/fill_outlines.ora): the layers are.
    const auto mismatch = ora::DecodeOra(Zip({oraType, Stack(oneLayer), {"a.png", Png(2, 2, red)}, {"mergedimage.png", Png(3, 3, green)}}));
    Check(bool(mismatch) && mismatch.mergedImageMismatch && mismatch.source == ora::Source::layers && mismatch.image.width == 4, "mismatched merged image");
    // Without layers the only picture in the file would be lost: not a blank success.
    Rejected(ora::DecodeOra(Zip({oraType, Stack(Wrap("")), {"mergedimage.png", Png(3, 3, green)}})), "invalid_stack", "mismatched merged image without layers");
    Check(bool(ora::DecodeOra(Zip({{"mimetype", Text("image/openraster\r\n")}, Stack(oneLayer), merged}))), "mimetype line end");
    auto commented = Zip({oraType, Stack(oneLayer), merged});
    Set(commented, commented.size() - 2, 5, 2);
    Put(commented, 0x4142434445, 5);
    Check(bool(ora::DecodeOra(commented)), "archive comment");
}
void Compositing() {
    const auto at = [](std::string_view content, std::uint32_t x, std::uint32_t y) {
        const auto result = ora::DecodeOra(Layers(Wrap(content)));
        Check(bool(result), result ? "" : result.failure->message);
        Check(result.source == ora::Source::layers, "layers were not used");
        return At(result.image, x, y);
    };
    const Pixel clear{0, 0, 0, 0};
    Check(at("<layer src='a.png' x='1' y='1'/>", 1, 1) == red && at("<layer src='a.png' x='1' y='1'/>", 0, 0) == clear, "offset");
    Check(at("<layer src='a.png' x='-1' y='-1'/>", 0, 0) == red && at("<layer src='a.png' x='-1' y='-1'/>", 1, 1) == clear, "negative offset");
    Check(at("<layer src='a.png' x='-900000' y='900000'/>", 0, 0) == clear, "off canvas");
    Check(at("<layer src='a.png'/><layer src='b.png'/>", 0, 0) == red, "first layer is on top");
    Check(at("<layer src='b.png'/><layer src='a.png'/>", 0, 0) == Pixel{127, 0, 128, 255}, "alpha over opaque");
    Check(at("<layer src='a.png' opacity='0.5'/>", 0, 0) == Pixel{255, 0, 0, 128}, "opacity");
    Check(at("<layer src='a.png' opacity='0,5'/>", 0, 0) == Pixel{255, 0, 0, 128}, "decimal comma");
    Check(at("<layer src='a.png' opacity='0'/>", 0, 0) == clear, "zero opacity");
    Check(at("<layer src='a.png' visibility='hidden'/><layer src='b.png'/>", 0, 0) == halfBlue, "hidden layer");
    Check(at("<stack visibility='hidden'><layer src='a.png' composite-op='svg:xor'/></stack><layer src='b.png'/>", 0, 0) == halfBlue, "hidden group");
    Check(at("<stack x='1'><stack y='2'><layer src='a.png' x='1'/></stack></stack>", 2, 2) == red, "nested offsets add");
    Check(at("<stack opacity='0.5'><layer src='a.png'/><layer src='b.png'/></stack>", 0, 0) == Pixel{255, 0, 0, 128}, "group opacity is applied to the group");
    Check(at("<stack opacity='0.5'><stack opacity='0.5'><layer src='a.png'/></stack></stack>", 0, 0) == Pixel{255, 0, 0, 64}, "nested group opacity");
    Check(at("<stack isolation='isolate'><layer src='a.png'/></stack>", 0, 0) == red, "isolated group");
    Check(at("<layer src='&#97;.png' name='&lt;&amp;&#x20AC;&gt;'/>", 0, 0) == red, "character references");
    Check(at("<!-- c --><layer src='a.png'><meta/></layer>text<?pi?><![CDATA[<]]><mypaint:x/>", 0, 0) == red, "ignored content");
    Check(at("", 0, 0) == clear, "empty stack");
    const auto counted = ora::DecodeOra(Layers("\xef\xbb\xbf<image w='4' h='4'><stack><stack visibility='hidden'><layer src='a.png'/></stack><layer src='b.png'/><m:x/></stack></image>"));
    Check(bool(counted) && counted.layers == 2 && counted.groups == 1 && counted.hidden == 1 && counted.extensionElements == 1, "stack counts");
}
void Krita() {
    const auto result = ora::DecodeKra(Zip({kraType, Doc("width='4' height='4'", "<layer visible='0' nodetype='paintlayer' keyframes='k.xml'/>"
        "<layer visible='1' nodetype='grouplayer'><layers><layer nodetype='paintlayer'/></layers></layer>"), merged}));
    Check(bool(result) && At(result.image, 3, 3) == green && result.layers == 2 && result.groups == 1 && result.hidden == 1 && result.animatedLayers == 1
              && !result.legacyMimetype, "Krita file");
    for (const auto type : {"", "application/zip"}) {
        const auto legacy = Zip({{"mimetype", Text(type)}, Doc(), merged});
        const auto old = ora::DecodeKra(legacy);
        Check(bool(old) && old.legacyMimetype && ora::SniffKra(legacy) && !ora::SniffOra(legacy), "legacy Krita mimetype");
    }
    // Some Krita builds write an empty ZIP64 record into every local header of an ordinary package.
    Buffer record;
    Put(record, 1, 2);
    Put(record, 16, 2);
    Put(record, 0, 8);
    Put(record, 0, 8);
    auto padded = merged;
    padded.localExtra = record;
    Check(bool(ora::DecodeKra(Zip({kraType, Doc(), padded}))), "empty ZIP64 record");
    const auto larger = ora::DecodeKra(Zip({kraType, Doc("width='3' height='3'"), merged}));
    Check(bool(larger) && larger.mergedImageMismatch && larger.canvasWidth == 3 && larger.image.width == 4, "Krita merged image of another size");
    const auto none = ora::DecodeKra(Zip({kraType, Doc(), {"preview.png", Png(4, 4, red)}}));
    Rejected(none, "no_flattened_image", "Krita without a merged image");
    Check(none.failure->message.find("no flattened image") != std::string::npos, "the message says so");
    Rejected(ora::DecodeKra(Zip({kraType, merged})), "missing_member", "Krita without maindoc.xml");
    Rejected(ora::DecodeKra(Zip({kraType, Doc("width='4'"), merged})), "invalid_document", "Krita without a size");
    Rejected(ora::DecodeKra(Zip({oraType, Doc(), merged})), "wrong_mimetype", "OpenRaster as Krita");
    Rejected(ora::DecodeKra(Zip({{"mimetype", {}}, merged})), "wrong_mimetype", "empty mimetype without maindoc.xml");
}
void Rejections() {
    const auto stack = [](std::string_view text, std::string_view code) { Rejected(ora::DecodeOra(Layers(text)), code, std::string(text)); };
    stack("<image w='4' h='4'><stack><layer src='a.png'></stack></image>", "xml_malformed");
    stack("<image w='4' w='4' h='4'><stack/></image>", "xml_malformed");
    stack("<image w='4' h='4'><stack/></image><image/>", "xml_malformed");
    stack("<image w='4' h='4'><stack name='&unknown;'/></image>", "xml_malformed");
    stack("<image w='4' h='4'><stack name='&#0;'/></image>", "xml_malformed");
    stack("<image w='4' h='4'><stack name='&#x110000;'/></image>", "xml_malformed");
    stack("<image w='4' h='4'><stack><!-- ", "xml_malformed");
    stack("", "xml_malformed");
    stack("<!DOCTYPE image [<!ENTITY a 'b'>]><image w='4' h='4'><stack/></image>", "xml_unsupported_doctype");
    stack("\xff\xfe<", "xml_unsupported_encoding");
    stack("<svg w='4' h='4'><stack/></svg>", "invalid_stack");
    for (const auto size : {"w='4'", "w='0' h='4'", "w='-4' h='4'", "w='4.5' h='4'", "w='four' h='4'", "w='99999999999' h='4'"})
        stack("<image " + std::string(size) + "><stack/></image>", "invalid_stack");
    stack("<image w='4' h='4'/>", "invalid_stack");
    stack("<image w='4' h='4'><stack/><stack/></image>", "invalid_stack");
    for (const auto bad : {"opacity='2'", "opacity='-0.1'", "opacity='nan'", "opacity=''", "visibility='maybe'", "x='1.5'", "x='inf'", "y='9999999'"})
        stack(Wrap("<layer src='a.png' " + std::string(bad) + "/>"), "invalid_stack");
    stack(Wrap("<layer/>"), "invalid_stack");
    stack(Wrap("<layer src='c.png'/>"), "missing_member");
    stack(Wrap("<layer src='stack.xml'/>"), "invalid_png");
    stack(Wrap("<text/>"), "unsupported_layer");
    stack(Wrap("<stack composite-op='svg:screen'/>"), "unsupported_composite_op");
    const auto named = ora::DecodeOra(Layers(Wrap("<layer src='a.png' composite-op='svg:color-dodge'/>")));
    Rejected(named, "unsupported_composite_op", "blending mode");
    Check(named.failure->message.find("svg:color-dodge") != std::string::npos, "the blending mode is named");
    const auto hostile = ora::DecodeOra(Layers(Wrap("<layer src='a.png' composite-op='&#x202E; secret'/>")));
    Rejected(hostile, "unsupported_composite_op", "hostile blending mode");
    Check(hostile.failure->message.find("secret") == std::string::npos, "source text reaches the message");

    Rejected(ora::DecodeOra({}), "wrong_magic", "empty source");
    Rejected(ora::DecodeOra(Text("not a zip file at all, clearly")), "wrong_magic", "not a ZIP");
    Rejected(ora::DecodeOra(Zip({Stack(oneLayer), merged})), "missing_mimetype", "no mimetype");
    Rejected(ora::DecodeOra(Zip({kraType, Stack(oneLayer), merged})), "wrong_mimetype", "Krita as OpenRaster");
    Rejected(ora::DecodeOra(Zip({{"mimetype", Buffer(257, std::byte{' '})}, Stack(oneLayer), merged})), "limit_exceeded", "long mimetype");
    Rejected(ora::DecodeOra(Zip({oraType, merged})), "missing_member", "no stack.xml");
    Rejected(ora::DecodeOra(Zip({oraType, Stack(oneLayer), {"mergedimage.png", Text("GIF89a")}})), "invalid_png", "merged image is not a PNG");
    Rejected(ora::DecodeOra(Zip({oraType, Stack(oneLayer), merged, merged})), "zip_malformed", "duplicate member");
    Buffer cut = merged.data;
    cut.resize(cut.size() - 12);
    Rejected(ora::DecodeOra(Zip({oraType, Stack(oneLayer), {"mergedimage.png", cut}})), "invalid_png", "truncated merged image");

    // ZIP structure. merged is member 2.
    const auto broken = [](const char* what, std::string_view code, const std::function<void(Buffer&, const Layout&)>& change) {
        Layout layout;
        auto file = Zip({oraType, Stack(oneLayer), merged}, &layout);
        change(file, layout);
        Rejected(ora::DecodeOra(file), code, what);
    };
    broken("encrypted", "zip_encrypted", [](Buffer& f, const Layout& l) { Set(f, l.central[2] + 8, 1, 2); });
    broken("encrypted local header", "zip_encrypted", [](Buffer& f, const Layout& l) { Set(f, l.local[2] + 6, 1, 2); });
    broken("AES method", "zip_encrypted", [](Buffer& f, const Layout& l) { Set(f, l.central[2] + 10, 99, 2); });
    broken("ZIP64 size", "zip_zip64_unsupported", [](Buffer& f, const Layout& l) { Set(f, l.central[2] + 24, 0xffffffff, 4); });
    broken("ZIP64 offset", "zip_zip64_unsupported", [](Buffer& f, const Layout& l) { Set(f, l.central[2] + 42, 0xffffffff, 4); });
    broken("ZIP64 local size", "zip_zip64_unsupported", [](Buffer& f, const Layout& l) { Set(f, l.local[2] + 18, 0xffffffff, 4); });
    broken("ZIP64 directory", "zip_zip64_unsupported", [](Buffer& f, const Layout& l) { Set(f, l.endOffset + 16, 0xffffffff, 4); });
    broken("LZMA method", "zip_unsupported", [](Buffer& f, const Layout& l) { Set(f, l.central[2] + 10, 14, 2); });
    broken("patch data", "zip_unsupported", [](Buffer& f, const Layout& l) { Set(f, l.central[2] + 8, 0x20, 2); });
    broken("second volume", "zip_unsupported", [](Buffer& f, const Layout& l) { Set(f, l.endOffset + 4, 1, 2); });
    broken("member on another volume", "zip_unsupported", [](Buffer& f, const Layout& l) { Set(f, l.central[2] + 34, 1, 2); });
    broken("CRC", "zip_crc_mismatch", [](Buffer& f, const Layout& l) { f[l.centralOffset - 20] ^= std::byte{1}; });
    broken("header CRC", "zip_malformed", [](Buffer& f, const Layout& l) { Set(f, l.local[2] + 14, 7, 4); });
    broken("local signature", "zip_malformed", [](Buffer& f, const Layout& l) { Set(f, l.local[2], 0, 4); });
    broken("local name", "zip_malformed", [](Buffer& f, const Layout& l) { Set(f, l.local[2] + 30, 'M', 1); });
    broken("offset past the members", "zip_malformed", [](Buffer& f, const Layout& l) { Set(f, l.central[2] + 42, l.centralOffset - 4, 4); });
    broken("stored sizes disagree", "zip_malformed", [](Buffer& f, const Layout& l) {
        Set(f, l.central[2] + 24, 50, 4);
        Set(f, l.local[2] + 22, 50, 4);
    });
    broken("impossible deflate ratio", "zip_malformed", [](Buffer& f, const Layout& l) {
        for (const auto at : {l.central[2] + 10, l.local[2] + 8}) Set(f, at, 8, 2);
        for (const auto at : {l.central[2] + 24, l.local[2] + 22}) Set(f, at, 150'000'000, 4);
    });
    broken("not deflate data", "zip_corrupt_data", [](Buffer& f, const Layout& l) {
        for (const auto at : {l.central[2] + 10, l.local[2] + 8}) Set(f, at, 8, 2);
    });
    broken("member count", "zip_malformed", [](Buffer& f, const Layout& l) { Set(f, l.endOffset + 8, 0x00020002, 4); });
    broken("huge member count", "zip_malformed", [](Buffer& f, const Layout& l) { Set(f, l.endOffset + 8, 0xfffefffe, 4); });
    broken("directory signature", "zip_malformed", [](Buffer& f, const Layout& l) { Set(f, l.central[1], 0, 4); });
    broken("directory size", "zip_malformed", [](Buffer& f, const Layout& l) { Set(f, l.endOffset + 12, 1, 4); });
    broken("trailing bytes", "truncated", [](Buffer& f, const Layout&) { Put(f, 0, 3); });
}
void AppendChunk(Buffer& out, std::string_view type, const Buffer& data) {
    auto body = Text(type);
    body.insert(body.end(), data.begin(), data.end());
    const auto big = [&](std::uint32_t value) { for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::byte>(value >> shift & 0xff)); };
    big(static_cast<std::uint32_t>(data.size()));
    out.insert(out.end(), body.begin(), body.end());
    big(Crc(body));
}
Buffer Zlib(const Buffer& data) { // stored blocks
    Buffer out{std::byte{0x78}, std::byte{0x01}};
    std::uint32_t a = 1, b = 0;
    for (const auto v : data) { a = (a + std::to_integer<std::uint32_t>(v)) % 65521; b = (b + a) % 65521; }
    for (std::size_t at = 0; at < data.size(); at += 65535) {
        const auto size = std::min<std::size_t>(65535, data.size() - at);
        Put(out, at + size == data.size(), 1);
        Put(out, size, 2);
        Put(out, ~size & 0xffff, 2);
        out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(at), data.begin() + static_cast<std::ptrdiff_t>(at + size));
    }
    for (const auto v : {b >> 8, b, a >> 8, a}) out.push_back(static_cast<std::byte>(v & 0xff));
    return out;
}
void BigSet(Buffer& out, std::size_t at, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) out[at + static_cast<std::size_t>(i)] = static_cast<std::byte>(value >> (24 - 8 * i) & 0xff);
}
// A gray profile with a linear tone curve, padded to `size`.
Buffer GrayProfile(std::size_t size = 156) {
    Buffer profile(size);
    BigSet(profile, 0, static_cast<std::uint32_t>(size));
    BigSet(profile, 16, 0x47524159);
    BigSet(profile, 128, 1);
    BigSet(profile, 132, 0x6b545243);
    BigSet(profile, 136, 144);
    BigSet(profile, 140, 12);
    BigSet(profile, 144, 0x63757276);
    return profile;
}
Buffer Iccp(const Buffer& stream) {
    auto data = Text(std::string_view("p\0\0", 3));
    data.insert(data.end(), stream.begin(), stream.end());
    return data;
}
// A gray 1x1 PNG of value 128 with the given chunks between IHDR and IDAT.
Buffer GrayPng(const std::function<void(Buffer&)>& colour) {
    auto png = Text("\x89PNG\r\n\x1a\n");
    AppendChunk(png, "IHDR", Text(std::string_view("\0\0\0\1\0\0\0\1\10\0\0\0\0", 13)));
    colour(png);
    AppendChunk(png, "IDAT", Zlib({std::byte{0}, std::byte{128}}));
    AppendChunk(png, "IEND", {});
    return png;
}
void ColourChunks() {
    const auto decode = [](const std::function<void(Buffer&)>& colour) {
        return ora::DecodeOra(Zip({oraType, Stack("<image w='1' h='1'><stack/></image>"), {"mergedimage.png", GrayPng(colour)}}));
    };
    const auto profile = Iccp(Zlib(GrayProfile()));
    const auto pq = Text(std::string_view("\x09\x10\0\1", 4)), srgb = Text(std::string_view("\1\x0d\0\1", 4)), gamma = Text(std::string_view("\0\0\xb1\x8f", 4));
    const auto linear = decode([&](Buffer& out) { AppendChunk(out, "gAMA", gamma); AppendChunk(out, "iCCP", profile); });
    Check(bool(linear) && linear.grayProfileApplied && At(linear.image, 0, 0) == Pixel{188, 188, 188, 255}, "gray profile");
    const auto points = decode([&](Buffer& out) { AppendChunk(out, "cICP", srgb); AppendChunk(out, "iCCP", profile); });
    Check(bool(points) && !points.grayProfileApplied && At(points.image, 0, 0) == Pixel{128, 128, 128, 255}, "sRGB code points win");
    // cICP outranks the profile, so a gray HDR picture must not be rendered through the profile.
    Rejected(decode([&](Buffer& out) { AppendChunk(out, "cICP", pq); AppendChunk(out, "iCCP", profile); }), "unsupported_png", "gray PQ with a profile");
    Rejected(decode([&](Buffer& out) { AppendChunk(out, "cICP", pq); AppendChunk(out, "cICP", srgb); }), "invalid_png", "two cICP chunks");
    Rejected(decode([&](Buffer& out) { AppendChunk(out, "iCCP", profile); AppendChunk(out, "iCCP", profile); }), "invalid_png", "two profiles");
    Rejected(decode([&](Buffer& out) { AppendChunk(out, "iCCP", profile); out.back() ^= std::byte{1}; }), "invalid_png", "profile checksum");
    Rejected(decode([&](Buffer& out) { AppendChunk(out, "cICP", srgb); out.back() ^= std::byte{1}; }), "invalid_png", "cICP checksum");
    auto header = profile;
    header[3] = std::byte{0x79};
    Rejected(decode([&](Buffer& out) { AppendChunk(out, "iCCP", header); }), "unsupported_colour_profile", "zlib header");
    // One small image with a large profile, used by many layers: the profile is inflated every time.
    const auto repeated = [&](int layers) {
        std::string content;
        for (int i = 0; i < layers; ++i) content += "<layer src='g.png'/>";
        const auto png = GrayPng([](Buffer& out) { AppendChunk(out, "iCCP", Iccp(Zlib(GrayProfile(2 * 1024 * 1024)))); });
        return ora::DecodeOra(Zip({oraType, Stack(Wrap(content)), {"g.png", png}}));
    };
    Check(bool(repeated(32)), "layer profiles at the limit");
    Rejected(repeated(33), "limit_exceeded", "layer profiles over the limit");
}
void LimitBoundaries() {
    const auto file = Zip({oraType, Stack(oneLayer), {"a.png", Png(2, 2, red)}, merged});
    const auto both = [&](const char* what, const std::function<void(ora::Limits&, bool)>& set, bool layers, std::string_view code = "limit_exceeded") {
        ora::Limits limits;
        const auto run = layers ? ora::CompositeOra : ora::DecodeOra;
        set(limits, true);
        const auto fits = run(file, limits);
        Check(bool(fits), std::string(what) + " at the limit: " + (fits ? "" : fits.failure->message));
        set(limits, false);
        Rejected(run(file, limits), code, what);
    };
    both("source", [&](ora::Limits& l, bool fits) { l.maximumSourceBytes = file.size() - !fits; }, false, "source_limit");
    both("pixels", [](ora::Limits& l, bool fits) { l.maximumPixels = 16 - !fits; }, false);
    both("side", [](ora::Limits& l, bool fits) { l.maximumDimension = 4 - !fits; }, false);
    both("canvas pixels", [](ora::Limits& l, bool fits) { l.maximumPixels = 16 - !fits; }, true);
    both("member", [](ora::Limits& l, bool fits) { l.maximumMemberBytes = merged.data.size() - !fits; }, false);
    both("inflated total", [](ora::Limits& l, bool fits) { l.maximumInflatedBytes = 16 + oneLayer.size() + merged.data.size() - !fits; }, false);
    both("XML bytes", [](ora::Limits& l, bool fits) { l.maximumXmlBytes = oneLayer.size() - !fits; }, false);
    both("XML depth", [](ora::Limits& l, bool fits) { l.maximumXmlDepth = 3 - !fits; }, false);
    both("canvas memory", [](ora::Limits& l, bool fits) { l.maximumCanvasBytes = 16 * 16 - !fits; }, true);
    both("composited pixels", [](ora::Limits& l, bool fits) { l.maximumCompositedPixels = 4 - !fits; }, true);
    // Many references to one image cost work each time.
    std::string many;
    for (int i = 0; i < 100; ++i) many += "<layer src='b.png'/>";
    ora::Limits limits;
    limits.maximumLayers = 100;
    limits.maximumCompositedPixels = 1600;
    Check(bool(ora::DecodeOra(Layers(Wrap(many)), limits)), "layers at the limit");
    limits.maximumCompositedPixels = 1599;
    Rejected(ora::DecodeOra(Layers(Wrap(many)), limits), "limit_exceeded", "repeated layer work");
    limits = {};
    limits.maximumLayers = 99;
    Rejected(ora::DecodeOra(Layers(Wrap(many)), limits), "limit_exceeded", "layer count");
    // Nested translucent groups each hold a canvas.
    std::string nested, closing;
    for (int i = 0; i < 100; ++i) {
        nested += "<stack opacity='0.9'>";
        closing += "</stack>";
    }
    Check(bool(ora::DecodeOra(Layers(Wrap(nested + "<layer src='a.png'/>" + closing)))), "deep groups");
    limits = {};
    limits.maximumCanvasBytes = 16 * 16 * 100;
    Rejected(ora::DecodeOra(Layers(Wrap(nested + "<layer src='a.png'/>" + closing)), limits), "limit_exceeded", "group buffers");
    // A canvas or merged image that is too large is refused from its header.
    Rejected(ora::DecodeOra(Layers("<image w='8192' h='4097'><stack/></image>")), "limit_exceeded", "canvas too large");
    Rejected(ora::DecodeOra(Layers("<image w='8193' h='1'><stack/></image>")), "limit_exceeded", "canvas too wide");
    auto huge = merged;
    Set(huge.data, 16, 0xffffff7f, 4);
    Rejected(ora::DecodeKra(Zip({kraType, Doc(), huge})), "limit_exceeded", "merged image too large");
}
struct Seed {
    const char* name;
    ora::DecodeResult (*decode)(std::span<const std::byte>, const ora::Limits&) noexcept;
    Buffer bytes;
};
bool Same(const ora::DecodeResult& a, const ora::DecodeResult& b) {
    return bool(a) == bool(b) && a.image.width == b.image.width && a.image.rgba8 == b.image.rgba8
        && (a ? a.layers == b.layers && a.membersRead == b.membersRead : a.failure->code == b.failure->code && a.failure->message == b.failure->message);
}
void DamagedSources(const registry::Registry& formats) {
    std::vector<Seed> seeds{
        {"stored", ora::DecodeOra, Zip({oraType, Stack(oneLayer), {"a.png", Png(2, 2, red)}, merged})},
        {"layers", ora::DecodeOra, Layers(Wrap("<stack opacity='0.5' x='1'><layer src='a.png' y='-1'/></stack><layer src='b.png'/>"))},
        {"krita", ora::DecodeKra, Zip({kraType, Doc("width='4' height='4'", "<layer nodetype='paintlayer'/>"), merged})}};
    for (const auto& sample : formats.samples()) seeds.push_back({"sample", sample.format == "kra" ? ora::DecodeKra : ora::DecodeOra, sample.bytes});
    std::uint32_t random = 0x2545f491;
    const auto next = [&] {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        return random;
    };
    ora::Limits limits; // keep hostile sizes cheap, as the server's small-image profile does
    limits.maximumPixels = 1u << 20;
    unsigned accepted = 0, refused = 0;
    for (const auto& seed : seeds) {
        Check(Same(seed.decode(seed.bytes, {}), seed.decode(seed.bytes, {})) && bool(seed.decode(seed.bytes, {})), std::string(seed.name) + " decodes deterministically");
        for (std::size_t size = 0; size < seed.bytes.size(); ++size) {
            // An exact-size copy lets a sanitizer see any read past the end.
            const Buffer prefix(seed.bytes.begin(), seed.bytes.begin() + static_cast<std::ptrdiff_t>(size));
            const auto result = seed.decode(prefix, limits);
            Check(!result && !result.failure->code.empty() && result.image.rgba8.empty(), std::string(seed.name) + " prefix accepted");
            Check(!ora::SniffOra(prefix) && !ora::SniffKra(prefix), "prefix recognised");
        }
        for (int round = 0; round < 6000; ++round) {
            auto mutated = seed.bytes;
            for (auto edits = 1 + next() % 4; edits > 0; --edits) {
                const auto at = next() % mutated.size();
                switch (next() % 4) {
                case 0: mutated[at] = static_cast<std::byte>(next()); break;
                case 1: mutated[at] ^= static_cast<std::byte>(1u << next() % 8); break;
                case 2: mutated[at] = std::byte{0xff}; break;
                default: Set(mutated, std::min<std::size_t>(at, mutated.size() - 4), next() % 2 ? next() : next() % 512, 4); break;
                }
            }
            const auto result = seed.decode(mutated, limits);
            if (result) {
                ++accepted;
                Check(result.image.rgba8.size() == std::size_t{result.image.width} * result.image.height * 4, "mutated image extent");
            } else {
                ++refused;
                Check(!result.failure->code.empty() && !result.failure->message.empty() && result.image.rgba8.empty(), "mutation failure is not typed");
            }
            (void)ora::SniffKra(mutated);
        }
        // Damage behind the checksum: mutate the XML and PNG bytes, then rebuild a consistent package.
        for (int round = 0; round < 3000; ++round) {
            auto text = Text(Wrap("<stack opacity='0.5' x='1'><layer src='a.png' y='-1'/></stack><layer src='b.png' name='&lt;'/>"));
            auto png = Png(4, 4, halfBlue);
            auto& target = round % 2 ? text : png;
            for (auto edits = 1 + next() % 3; edits > 0; --edits) target[next() % target.size()] = static_cast<std::byte>(round % 4 == 1 ? "<>/='\"& &;x0"[next() % 13] : static_cast<char>(next()));
            const auto result = ora::DecodeOra(Zip({oraType, {"stack.xml", text}, {"a.png", Png(2, 2, red)}, {"b.png", png}}), limits);
            Check(bool(result) || !result.failure->code.empty(), "content mutation");
        }
    }
    std::printf("Mutations: %u accepted, %u typed failures\n", accepted, refused);
}
void Registry(const registry::Registry& formats) {
    Check(formats.formats().size() == 2 && formats.format("ora") && formats.format("kra") && formats.encoders().empty(), "registered formats");
    Check(formats.formatForFileName("Art.KRA")->id == "kra" && formats.formatForFileName("a.ora")->mediaType == "image/openraster", "extensions");
    Check(formats.samples().size() == 3, "samples");
    auto writable = formats; // the generic route needs an image writer: raw RGBA
    registry::FormatInfo raw;
    raw.id = "raw"; raw.family = "image"; raw.extensions = {"raw"}; raw.mediaType = "application/octet-stream";
    writable.addFormat(raw);
    registry::Encoder encoder;
    encoder.format = "raw"; encoder.model = "image";
    encoder.run = [](const registry::Model& model, const registry::Options&, const registry::Limits&) {
        registry::Encoded result;
        for (const auto value : registry::ModelAs<image::Image>(model).rgba8) result.bytes.push_back(std::byte{value});
        return result;
    };
    writable.addEncoder(encoder);
    for (const auto& sample : writable.samples()) {
        const auto first = writable.convert(sample.format, "raw", sample.bytes), second = writable.convert(sample.format, "raw", sample.bytes);
        Check(bool(first) && first.bytes == second.bytes && first.report == second.report, "sample " + sample.name);
        Check(writable.format(sample.format)->sniff(sample.bytes) && !writable.format(sample.format == "ora" ? "kra" : "ora")->sniff(sample.bytes), "sniff " + sample.name);
        const auto report = [&](std::string_view name) {
            for (const auto& [key, value] : first.report)
                if (key == name) return value;
            return std::string("(absent)");
        };
        Check(report("layers_flattened") == (sample.name == "layers-only" ? "2" : "1"), "report layers " + sample.name);
        Check(report("image_source") == (sample.name == "layers-only" ? "layers" : "mergedimage.png"), "report source " + sample.name);
        Check(report("canvas_width") == report("width"), "report canvas " + sample.name);
        registry::Options options;
        options.set("quality", "5");
        Check(writable.convert(sample.format, "raw", sample.bytes, options).failure->code == "invalid_options", "unknown option accepted");
        registry::Limits limits;
        limits.maximumModelBytes = 8;
        Check(writable.convert(sample.format, "raw", sample.bytes, {}, limits).failure->code == "limit_exceeded", "model limit ignored");
        limits = {};
        limits.maximumSourceBytes = 8;
        Check(writable.convert(sample.format, "raw", sample.bytes, {}, limits).failure->code == "source_limit", "source limit ignored");
    }
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(ora::revision).c_str()); return 0; }
    try {
        registry::Registry formats;
        arken_fmt_ora_register(formats);
        MergedImage();
        Compositing();
        Krita();
        Rejections();
        ColourChunks();
        LimitBoundaries();
        Registry(formats);
        DamagedSources(formats);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::printf("OpenRaster and Krita checks passed: %u\n", checks);
    return 0;
}
