#include "detail.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <algorithm>
#include <cmath>
#include <new>

namespace arken::fmt::ora {
namespace {
namespace image = arken::image::v1;
using namespace detail;
constexpr std::string_view mergedName = "mergedimage.png", stackName = "stack.xml", mainName = "maindoc.xml",
    mimetypeName = "mimetype", oraType = "image/openraster", kraType = "application/x-krita";
constexpr std::string_view normalBlend = "svg:src-over";
constexpr std::uint64_t maximumMimetypeBytes = 256;
// All layers together. A few kilobytes of PNG can hold a 4 MiB profile that every layer inflates again.
constexpr std::uint64_t maximumLayerProfileBytes = 64ull * 1024 * 1024;

const std::string* Find(const std::vector<XmlAttribute>& attributes, std::string_view name) {
    for (const auto& attribute : attributes)
        if (attribute.name == name) return &attribute.value;
    return nullptr;
}
std::string_view Text(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
std::string_view Trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    return first == text.npos ? std::string_view{} : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}
// from_chars is locale independent; some writers use the decimal comma of their locale.
std::optional<double> Real(std::string_view source) {
    std::string text(Trim(source).substr(0, 64));
    std::replace(text.begin(), text.end(), ',', '.');
    double value = 0;
    const auto parsed = arken::number_text::FromChars(text.data(), text.data() + text.size(), value);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || !std::isfinite(value)) return std::nullopt;
    return value;
}
[[noreturn]] void InvalidStack(std::string message) { Fail("invalid_stack", std::move(message)); }
std::int32_t Offset(const std::vector<XmlAttribute>& attributes, std::string_view name) {
    const auto* text = Find(attributes, name);
    if (!text) return 0;
    const auto value = Real(*text);
    if (!value || *value != std::trunc(*value) || std::abs(*value) > 1'000'000)
        InvalidStack("A layer offset in stack.xml is not a whole number of pixels within 1000000.");
    return static_cast<std::int32_t>(*value);
}
std::uint32_t Extent(const std::vector<XmlAttribute>& attributes, std::string_view name) {
    const auto* text = Find(attributes, name);
    const auto value = text ? Real(*text) : std::nullopt;
    if (!value || *value != std::trunc(*value) || *value < 1 || *value > 4'000'000'000.0) return 0;
    return static_cast<std::uint32_t>(*value);
}
// Names from the file are repeated in a message only when they are short and plain.
std::string Plain(std::string_view text) {
    if (text.empty() || text.size() > 48) return "(unprintable)";
    for (const char c : text)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ':' || c == '-' || c == '_' || c == '.'))
            return "(unprintable)";
    return std::string(text);
}
std::string Size(std::uint64_t width, std::uint64_t height) { return std::to_string(width) + "x" + std::to_string(height); }

void CheckSize(std::string_view what, std::uint32_t width, std::uint32_t height, const Limits& limits) {
    if (width > limits.maximumDimension || height > limits.maximumDimension || std::uint64_t{width} * height > limits.maximumPixels)
        Fail("limit_exceeded", std::string(what) + " is " + Size(width, height) + " pixels; at most " + std::to_string(limits.maximumDimension)
            + " per side and " + std::to_string(limits.maximumPixels) + " in total are admitted.");
}
struct Dimensions {
    std::uint32_t width = 0, height = 0;
};
Dimensions PngSize(std::string_view what, Bytes png) {
    constexpr std::string_view signature("\x89PNG\r\n\x1a\n", 8);
    if (png.size() < 33 || std::string_view(reinterpret_cast<const char*>(png.data()), 8) != signature || B32(png, 12) != 0x49484452u)
        Fail("invalid_png", std::string(what) + " is not a PNG image.");
    const Dimensions size{B32(png, 16), B32(png, 20)};
    if (!size.width || !size.height) Fail("invalid_png", std::string(what) + " has no pixels.");
    return size;
}
std::string_view PngCode(image::DecodeError error) {
    using E = image::DecodeError;
    switch (error) {
    case E::unsupported_content: return "unsupported_png";
    case E::input_too_large: case E::resource_limit: return "limit_exceeded";
    case E::allocation_failed: return "allocation_failed";
    default: return "invalid_png";
    }
}
image::Image DecodePng(std::string_view what, std::vector<std::byte> png, const Limits& limits, bool& grayProfile) {
    const auto size = PngSize(what, png);
    CheckSize(what, size.width, size.height, limits);
    const auto prepared = PreparePng(std::move(png));
    image::DecodeOptions options;
    options.maximumSourceBytes = limits.maximumMemberBytes;
    options.maximumPixels = std::min<std::uint64_t>(limits.maximumPixels, 32ull * 1024 * 1024); // the codec's own ceiling
    options.maximumDimension = std::min<std::uint32_t>(limits.maximumDimension, 8192);
    options.allowPng16BitRenderingDerivative = true;
    auto decoded = image::DecodeRasterImage(image::Format::png, prepared.bytes, options);
    if (!decoded) Fail(std::string(PngCode(decoded.issue.code)),
        std::string(what) + " cannot be decoded. " + std::string(image::ErrorMessage(decoded.issue.code)));
    if (prepared.toneCurve) {
        grayProfile = true;
        auto& rgba = decoded.image.rgba8;
        for (std::size_t i = 0; i < rgba.size(); i += 4)
            for (std::size_t c = 0; c < 3; ++c) rgba[i + c] = (*prepared.toneCurve)[rgba[i + c]];
    }
    return std::move(decoded.image);
}

// stack.xml in document order (topmost first). A group is an open node, its content and a close node.
struct Node {
    enum class Kind { open, close, layer } kind = Kind::layer;
    std::size_t match = 0;        // the other end of a group
    std::int32_t x = 0, y = 0;    // absolute: enclosing group offsets are added
    float opacity = 1;
    bool hidden = false;
    std::string blend;            // empty for normal
    std::string source;           // layer member name
    std::string unsupported;      // an unknown element of the OpenRaster vocabulary (never prefixed)
};
struct Stack {
    std::uint32_t width = 0, height = 0;
    std::vector<Node> nodes;
};
Stack ParseStack(std::string_view xml, const Limits& limits, DecodeResult& result) {
    Stack stack;
    std::vector<std::size_t> groups; // open nodes of the enclosing groups
    std::vector<std::uint32_t> groupDepths;
    std::uint32_t skipDepth = 0;     // inside a layer or an unknown element: content is not part of the stack
    bool rootStack = false;
    XmlHandler handler;
    handler.start = [&](std::string_view name, const std::vector<XmlAttribute>& attributes, std::uint32_t depth) {
        if (depth == 1) {
            if (name != "image") InvalidStack("The root element of stack.xml is not image.");
            stack.width = Extent(attributes, "w");
            stack.height = Extent(attributes, "h");
            if (!stack.width || !stack.height) InvalidStack("stack.xml does not declare a valid canvas size.");
            return;
        }
        if (skipDepth) return;
        const bool group = name == "stack", layer = name == "layer";
        if (groups.empty()) {
            if (!group) { // image-level metadata is not picture content
                skipDepth = depth;
                return;
            }
            if (rootStack) InvalidStack("stack.xml has more than one root stack.");
            rootStack = true;
        }
        if (result.layers + result.groups + result.extensionElements >= limits.maximumLayers)
            Fail("limit_exceeded", "The image has more layers than this conversion admits (" + std::to_string(limits.maximumLayers) + ").");
        Node node;
        if (!group && !layer) {
            ++result.extensionElements;
            skipDepth = depth;
            if (name.find(':') == name.npos) {
                node.unsupported = Plain(name);
                stack.nodes.push_back(std::move(node));
            }
            return;
        }
        if (!groups.empty()) {
            node.x = stack.nodes[groups.back()].x;
            node.y = stack.nodes[groups.back()].y;
        }
        node.x += Offset(attributes, "x");
        node.y += Offset(attributes, "y");
        if (std::abs(node.x) > 100'000'000 || std::abs(node.y) > 100'000'000) InvalidStack("Nested layer offsets in stack.xml are too large.");
        if (const auto* text = Find(attributes, "opacity")) {
            const auto value = Real(*text);
            if (!value || *value < 0 || *value > 1) InvalidStack("A layer opacity in stack.xml is not a number from 0 to 1.");
            node.opacity = static_cast<float>(*value);
        }
        if (const auto* text = Find(attributes, "visibility")) {
            if (*text != "visible" && *text != "hidden") InvalidStack("A layer visibility in stack.xml is neither visible nor hidden.");
            node.hidden = *text == "hidden";
        }
        if (const auto* text = Find(attributes, "composite-op"); text && *text != normalBlend) node.blend = Plain(*text);
        if (node.hidden) ++result.hidden;
        if (group) {
            node.kind = Node::Kind::open;
            if (!groups.empty()) ++result.groups; // the root stack is the image itself
            groups.push_back(stack.nodes.size());
            groupDepths.push_back(depth);
        } else {
            ++result.layers;
            skipDepth = depth;
            if (const auto* text = Find(attributes, "src")) node.source = *text;
        }
        stack.nodes.push_back(std::move(node));
    };
    handler.end = [&](std::uint32_t depth) {
        if (skipDepth) {
            if (depth == skipDepth) skipDepth = 0;
            return;
        }
        if (groups.empty() || groupDepths.back() != depth) return;
        Node node;
        node.kind = Node::Kind::close;
        node.match = groups.back();
        stack.nodes[groups.back()].match = stack.nodes.size();
        stack.nodes.push_back(std::move(node));
        groups.pop_back();
        groupDepths.pop_back();
    };
    ParseXml(xml, limits.maximumXmlDepth, handler);
    if (!rootStack) InvalidStack("stack.xml has no layer stack.");
    return stack;
}

// Accumulates premultiplied float RGBA in the 8-bit (sRGB-encoded) component space. With normal
// blending only, an isolated and a non-isolated group give the same picture, so a group needs a
// buffer of its own only when its opacity is below one.
class Compositor {
public:
    Compositor(Package& package, const Stack& stack, const Limits& limits, DecodeResult& result)
        : package_(package), stack_(stack), limits_(limits), result_(result),
          canvas_(std::uint64_t{stack.width} * stack.height), work_(limits.maximumCompositedPixels) {}
    void run() {
        CheckSize("The canvas", stack_.width, stack_.height, limits_);
        check();
        push();
        std::vector<std::size_t> buffered; // close nodes whose group owns the top buffer
        visit([&](std::size_t index, const Node& node) {
            if (node.kind == Node::Kind::layer) layer(node);
            else if (node.kind == Node::Kind::close) {
                if (stack_.nodes[node.match].opacity >= 1) return;
                charge(canvas_);
                push();
                buffered.push_back(index);
            } else if (!buffered.empty() && buffered.back() == node.match) {
                buffered.pop_back();
                merge(node.opacity);
            }
        });
        finish();
    }

private:
    // Bottom to top, leaving out hidden groups with their content and hidden layers.
    template <class Visit> void visit(Visit&& accept) const {
        for (auto i = stack_.nodes.size(); i-- > 0;) {
            const auto& node = stack_.nodes[i];
            if (node.kind == Node::Kind::close && stack_.nodes[node.match].hidden) {
                i = node.match;
                continue;
            }
            if (!node.hidden) accept(i, node);
        }
    }
    // Everything that can be refused from the description alone is, before any pixel is decoded.
    void check() const {
        visit([&](std::size_t, const Node& node) {
            if (!node.unsupported.empty())
                Fail("unsupported_layer", "The image has no usable flattened image and its stack uses the unsupported element '" + node.unsupported + "'.");
            if (!node.blend.empty())
                Fail("unsupported_composite_op", "The image has no usable flattened image and a layer uses the blending mode '" + node.blend
                    + "'; layers are only composited with normal blending (svg:src-over).");
            if (node.kind != Node::Kind::layer) return;
            if (node.source.empty()) InvalidStack("A layer in stack.xml names no image file.");
            if (!package_.has(node.source)) Fail("missing_member", "A layer image named by stack.xml is not in the package.");
        });
    }
    void charge(std::uint64_t pixels) {
        if (pixels > work_) Fail("limit_exceeded", "The layers hold more pixels in total than this conversion admits.");
        work_ -= pixels;
    }
    void push() {
        const auto bytes = canvas_ * 4 * sizeof(float);
        if (bytes * (buffers_.size() + 1) > limits_.maximumCanvasBytes)
            Fail("limit_exceeded", "Compositing the layers needs more memory than this conversion admits.");
        buffers_.emplace_back(static_cast<std::size_t>(canvas_ * 4), 0.0f);
    }
    void merge(float opacity) {
        const auto top = std::move(buffers_.back());
        buffers_.pop_back();
        auto& below = buffers_.back();
        for (std::size_t i = 0; i < top.size(); i += 4) {
            const float alpha = top[i + 3] * opacity;
            if (alpha == 0) continue;
            for (std::size_t c = 0; c < 4; ++c) below[i + c] = top[i + c] * opacity + below[i + c] * (1 - alpha);
        }
    }
    void layer(const Node& node) {
        auto png = package_.read(node.source, limits_.maximumMemberBytes);
        const auto size = PngSize("A layer image", png);
        CheckSize("A layer image", size.width, size.height, limits_);
        charge(std::uint64_t{size.width} * size.height);
        const auto profile = ProfileBytes(png, profiles_);
        if (profile > profiles_) Fail("limit_exceeded", "The colour profiles of the layers are larger in total than this conversion admits.");
        profiles_ -= profile;
        const auto pixels = DecodePng("A layer image", std::move(png), limits_, result_.grayProfileApplied);
        result_.image.sourceBitsPerChannel = std::max(result_.image.sourceBitsPerChannel, pixels.sourceBitsPerChannel);
        const std::int64_t left = std::max(0, node.x), top = std::max(0, node.y);
        const auto right = std::min<std::int64_t>(stack_.width, std::int64_t{node.x} + size.width);
        const auto bottom = std::min<std::int64_t>(stack_.height, std::int64_t{node.y} + size.height);
        auto& canvas = buffers_.back();
        for (auto y = top; y < bottom; ++y)
            for (auto x = left; x < right; ++x) {
                const auto* from = pixels.rgba8.data() + (static_cast<std::size_t>(y - node.y) * size.width + static_cast<std::size_t>(x - node.x)) * 4;
                auto* to = canvas.data() + (static_cast<std::size_t>(y) * stack_.width + static_cast<std::size_t>(x)) * 4;
                const float alpha = static_cast<float>(from[3]) / 255.0f * node.opacity;
                if (alpha == 0) continue;
                for (int c = 0; c < 3; ++c) to[c] = static_cast<float>(from[c]) / 255.0f * alpha + to[c] * (1 - alpha);
                to[3] = alpha + to[3] * (1 - alpha);
            }
    }
    void finish() {
        const auto& canvas = buffers_.front();
        auto& out = result_.image;
        out.width = stack_.width;
        out.height = stack_.height;
        out.rgba8.assign(canvas.size(), 0);
        const auto quantize = [](float value) { return static_cast<std::uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f); };
        for (std::size_t i = 0; i < canvas.size(); i += 4) {
            const auto alpha = quantize(canvas[i + 3]);
            if (!alpha) continue;
            for (std::size_t c = 0; c < 3; ++c) out.rgba8[i + c] = quantize(canvas[i + c] / canvas[i + 3]);
            out.rgba8[i + 3] = alpha;
        }
    }

    Package& package_;
    const Stack& stack_;
    const Limits& limits_;
    DecodeResult& result_;
    std::uint64_t canvas_, work_, profiles_ = maximumLayerProfileBytes;
    std::vector<std::vector<float>> buffers_;
};

std::string Mimetype(Package& package) {
    if (!package.has(mimetypeName)) Fail("missing_mimetype", "The ZIP package has no mimetype member, so it is not an OpenRaster or Krita file.");
    return std::string(Trim(Text(package.read(mimetypeName, maximumMimetypeBytes))));
}
bool LegacyKrita(const Package& package, std::string_view type) {
    return (type.empty() || type == "application/zip") && package.has(mainName) && !package.has(stackName);
}
void ReadMerged(std::vector<std::byte> png, const Limits& limits, DecodeResult& result) {
    result.source = Source::mergedImage;
    result.image = DecodePng("The flattened image", std::move(png), limits, result.grayProfileApplied);
}
void ReadOra(Bytes bytes, const Limits& limits, bool layersOnly, DecodeResult& result) {
    Package package(bytes, limits);
    result.members = package.members();
    if (Mimetype(package) != oraType) Fail("wrong_mimetype", "The package does not declare the OpenRaster media type.");
    if (!package.has(stackName)) Fail("missing_member", "The OpenRaster package has no stack.xml.");
    const auto stack = ParseStack(Text(package.read(stackName, limits.maximumXmlBytes)), limits, result);
    result.canvasWidth = stack.width;
    result.canvasHeight = stack.height;
    if (!layersOnly && package.has(mergedName)) {
        auto png = package.read(mergedName, limits.maximumMemberBytes);
        const auto size = PngSize("The flattened image", png);
        result.mergedImageMismatch = size.width != stack.width || size.height != stack.height;
        if (!result.mergedImageMismatch) {
            ReadMerged(std::move(png), limits, result);
            result.membersRead = package.membersRead();
            return;
        }
    }
    // No flattened image, or one that is not a picture of the whole canvas.
    if (result.mergedImageMismatch && !result.layers)
        InvalidStack("The flattened image is not the size of the canvas and stack.xml has no layers to use instead.");
    result.source = Source::layers;
    Compositor(package, stack, limits, result).run();
    result.membersRead = package.membersRead();
}
void ReadKra(Bytes bytes, const Limits& limits, bool, DecodeResult& result) {
    Package package(bytes, limits);
    result.members = package.members();
    const auto type = Mimetype(package);
    result.legacyMimetype = type != kraType;
    if (result.legacyMimetype && !LegacyKrita(package, type)) Fail("wrong_mimetype", "The package does not declare the Krita media type.");
    if (!package.has(mainName)) Fail("missing_member", "The Krita package has no maindoc.xml.");
    bool imageSeen = false;
    XmlHandler handler;
    handler.start = [&](std::string_view name, const std::vector<XmlAttribute>& attributes, std::uint32_t) {
        if (name == "IMAGE" && !imageSeen) {
            imageSeen = true;
            result.canvasWidth = Extent(attributes, "width");
            result.canvasHeight = Extent(attributes, "height");
        } else if (name == "layer" || name == "LAYER") {
            const auto* kind = Find(attributes, "nodetype");
            if (!kind) kind = Find(attributes, "layertype"); // Krita 1.x
            ++(kind && *kind == "grouplayer" ? result.groups : result.layers);
            const auto* visible = Find(attributes, "visible");
            if (visible && *visible == "0") ++result.hidden;
            if (Find(attributes, "keyframes")) ++result.animatedLayers;
        }
    };
    ParseXml(Text(package.read(mainName, limits.maximumXmlBytes)), limits.maximumXmlDepth, handler);
    if (!result.canvasWidth || !result.canvasHeight) Fail("invalid_document", "maindoc.xml does not declare a valid canvas size.");
    if (!package.has(mergedName))
        Fail("no_flattened_image", "The Krita file has no flattened image (mergedimage.png). Open it in Krita and save it again to add one; "
            "Krita's own layer data is not rendered by this converter.");
    auto png = package.read(mergedName, limits.maximumMemberBytes);
    const auto size = PngSize("The flattened image", png);
    result.mergedImageMismatch = size.width != result.canvasWidth || size.height != result.canvasHeight;
    ReadMerged(std::move(png), limits, result);
    result.membersRead = package.membersRead();
}
using Reader = void (*)(Bytes, const Limits&, bool, DecodeResult&);
DecodeResult Run(Reader read, Bytes bytes, const Limits& limits, bool layersOnly) noexcept {
    DecodeResult result;
    Failure failure;
    try {
        try {
            read(bytes, limits, layersOnly, result);
            return result;
        } catch (Failure& thrown) {
            failure = std::move(thrown);
        } catch (const std::bad_alloc&) {
            failure = {"allocation_failed", "The conversion ran out of memory."}; // short code, message on the freed heap
        }
        result = {};
        result.failure = std::move(failure);
    } catch (...) {
        result = {};
        result.failure.emplace(); // even the message could not be allocated
    }
    return result;
}
// Cheap enough for every ZIP: the directory, plus one member of at most 256 bytes.
bool Declares(Bytes bytes, bool krita) noexcept {
    try {
        Limits limits;
        limits.maximumSourceBytes = bytes.size();
        Package package(bytes, limits);
        const auto type = Mimetype(package);
        return krita ? type == kraType || LegacyKrita(package, type) : type == oraType;
    } catch (...) {
        return false;
    }
}
}
DecodeResult DecodeOra(std::span<const std::byte> bytes, const Limits& limits) noexcept { return Run(ReadOra, bytes, limits, false); }
DecodeResult CompositeOra(std::span<const std::byte> bytes, const Limits& limits) noexcept { return Run(ReadOra, bytes, limits, true); }
DecodeResult DecodeKra(std::span<const std::byte> bytes, const Limits& limits) noexcept { return Run(ReadKra, bytes, limits, false); }
bool SniffOra(std::span<const std::byte> bytes) noexcept { return Declares(bytes, false); }
bool SniffKra(std::span<const std::byte> bytes) noexcept { return Declares(bytes, true); }
} // namespace arken::fmt::ora
