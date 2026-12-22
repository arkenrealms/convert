#include "arken_fmt_legacyimg_v1/legacyimg.hpp"
#include <algorithm>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace legacy = arken::fmt::legacyimg;
legacy::Limits Bounded(const registry::Limits& limits) {
    legacy::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumPixels = std::min(bounded.maximumPixels, limits.maximumModelBytes / 4); // RGBA8
    bounded.maximumPaletteEntries = limits.maximumItems;
    return bounded;
}
struct Entry {
    legacy::Format format;
    const char *id, *name, *mediaType;
    std::vector<std::string> extensions;
    const char *readNotes, *writeNotes;
    std::vector<registry::OptionSpec> readOptions, writeOptions;
};
void Add(registry::Registry& target, Entry entry) {
    const auto format = entry.format;
    registry::FormatInfo info;
    info.id = entry.id;
    info.name = entry.name;
    info.family = "image";
    info.extensions = std::move(entry.extensions);
    info.mediaType = entry.mediaType;
    info.sniff = [format](registry::Bytes bytes) { return legacy::Sniff(format, bytes); };
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = entry.id;
    decoder.model = std::string(registry::kind::image);
    decoder.options = std::move(entry.readOptions);
    decoder.notes = entry.readNotes;
    decoder.run = [format](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        legacy::DecodeOptions decode;
        std::string alpha = "auto";
        if (!options.choice("ras_alpha", {"auto", "ignore", "use"}, alpha))
            return registry::DecodeFailure("invalid_options", "ras_alpha must be auto, ignore or use.");
        decode.rasAlpha = alpha == "use" ? legacy::RasAlpha::use : alpha == "ignore" ? legacy::RasAlpha::ignore : legacy::RasAlpha::automatic;
        auto decoded = legacy::Decode(format, source, Bounded(limits), decode);
        if (!decoded) return registry::DecodeFailure(std::string(legacy::ErrorCode(decoded.error)), std::string(decoded.message));
        registry::Decoded result;
        result.report = {{"width", std::to_string(decoded.image.width)}, {"height", std::to_string(decoded.image.height)},
            {"source_bits_per_channel", std::to_string(decoded.image.sourceBitsPerChannel)}};
        result.report.insert(result.report.end(), decoded.report.begin(), decoded.report.end());
        result.model = registry::MakeModel(registry::kind::image, std::move(decoded.image));
        return result;
    };
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = entry.id;
    encoder.model = std::string(registry::kind::image);
    encoder.options = std::move(entry.writeOptions);
    encoder.notes = entry.writeNotes;
    encoder.run = [format](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        legacy::EncodeOptions encode;
        if (!options.boolean("sgi_rle", encode.sgiRle)) return registry::EncodeFailure("invalid_options", "sgi_rle must be true or false.");
        std::string bilevel = "strict";
        if (!options.choice("bilevel", {"strict", "threshold"}, bilevel))
            return registry::EncodeFailure("invalid_options", "bilevel must be strict or threshold.");
        encode.bilevelThreshold = bilevel == "threshold";
        auto encoded = legacy::Encode(format, registry::ModelAs<arken::image::v1::Image>(model), Bounded(limits), encode);
        if (!encoded) return registry::EncodeFailure(std::string(legacy::ErrorCode(encoded.error)), std::string(encoded.message));
        registry::Encoded result;
        result.bytes = std::move(encoded.bytes);
        result.report = std::move(encoded.report);
        return result;
    };
    target.addEncoder(std::move(encoder));
}
void AddSample(registry::Registry& target, std::string format, std::string name, std::string_view bytes) {
    registry::Sample sample;
    sample.format = std::move(format);
    sample.name = std::move(name);
    for (const char c : bytes) sample.bytes.push_back(std::byte(static_cast<unsigned char>(c)));
    target.addSample(std::move(sample));
}
template <std::size_t N> std::string_view Literal(const char (&text)[N]) { return {text, N - 1}; }
}

void arken_fmt_legacyimg_register(registry::Registry& target) {
    using F = legacy::Format;
    const registry::OptionSpec bilevel{"bilevel", "choice:strict|threshold", "strict",
        "strict rejects an image that is not purely opaque black and white; threshold composites it on white and splits luminance at half."};
    Add(target, {F::xbm, "xbm", "X BitMap", "image/x-xbitmap", {"xbm"},
        "C source with width and height defines and an array of char (X11) or short (X10) elements, hexadecimal, decimal or octal. Set bits are black. The hotspot is dropped.",
        "X11 form. Pure black and white images only unless bilevel=threshold.", {}, {bilevel}});
    Add(target, {F::xpm, "xpm", "X PixMap", "image/x-xpixmap", {"xpm"},
        "XPM3 and XPM2 with any characters per pixel; #RGB to #RRRRGGGGBBBB, rgb:r/g/b, X11 colour names and None. Colours wider than 8 bits are rounded; hotspots, symbolic names and extensions are dropped. XPM1 is rejected.",
        "XPM3 with an exact palette of at most 65536 colours; more colours or partial transparency are rejected.", {}, {}});
    Add(target, {F::sgi, "sgi", "SGI image", "image/sgi", {"sgi", "rgb", "rgba", "bw"},
        "Verbatim and RLE, 8 and 16 bits per sample (16 rounded to 8), 1 to 4 channels. Dithered, screen-index and colour-map files are rejected.",
        "8 bits per sample; one channel for opaque gray, three for opaque colour, four with transparency.", {},
        {{"sgi_rle", "boolean", "true", "Run-length encode the rows; false writes them verbatim."}}});
    Add(target, {F::ras, "ras", "Sun raster", "image/x-sun-raster", {"ras", "sun"},
        "Old, standard, byte-encoded (RLE) and RGB types at depths 1, 8, 24 and 32, and 4 with a colour map. TIFF, IFF and experimental types and raw colour maps are rejected.",
        "Standard type, 24-bit, or 32-bit with alpha in the pad byte when the image has transparency.",
        {{"ras_alpha", "choice:auto|ignore|use", "auto", "Pad byte of 32-bit pixels: auto uses it as alpha unless every one is zero."}}, {}});
    Add(target, {F::wbmp, "wbmp", "Wireless bitmap", "image/vnd.wap.wbmp", {"wbmp"},
        "Type 0 (uncompressed black and white); a bit-field extension header is skipped.",
        "Type 0. Pure black and white images only unless bilevel=threshold.", {}, {bilevel}});
    Add(target, {F::farbfeld, "farbfeld", "farbfeld", "image/x-farbfeld", {"ff"},
        "16-bit RGBA rounded to 8 bits per channel.", "Each 8-bit value is widened exactly to 16 bits.", {}, {}});

    AddSample(target, "xbm", "x11-9x2", "#define dot_width 9\n#define dot_height 2\nstatic unsigned char dot_bits[] = {\n   0x55, 0x01, 0xaa, 0x00};\n");
    AddSample(target, "xpm", "names-and-none", "/* XPM */\nstatic char * dot_xpm[] = {\n\"3 2 4 2\",\n\"   c None\",\n\".. c navy blue\",\n\"XX c #F80\",\n\"oo c #0000FFFF8080\",\n\"  ..XX\",\n\"oo..  \"};\n");
    // 4x2, one channel, RLE: bottom row four times 0x40, top row 0x00 0xff 0x10 0x20.
    std::string sgi = std::string("\x01\xda\x01\x01\x00\x02\x00\x04\x00\x02\x00\x01\x00\x00\x00\x00\x00\x00\x00\xff", 20);
    sgi.resize(512);
    sgi += Literal("\x00\x00\x02\x10\x00\x00\x02\x13\x00\x00\x00\x03\x00\x00\x00\x06\x04\x40\x00\x84\x00\xff\x10\x20\x00");
    AddSample(target, "sgi", "gray-rle", sgi);
    AddSample(target, "ras", "rgb-24", Literal("\x59\xa6\x6a\x95\x00\x00\x00\x01\x00\x00\x00\x02\x00\x00\x00\x18\x00\x00\x00\x08\x00\x00\x00\x01"
        "\x00\x00\x00\x00\x00\x00\x00\x00\x10\x20\x30\x00\xff\x80\x00\x00"));
    AddSample(target, "ras", "palette-rle", Literal("\x59\xa6\x6a\x95\x00\x00\x00\x03\x00\x00\x00\x02\x00\x00\x00\x08\x00\x00\x00\x07\x00\x00\x00\x02"
        "\x00\x00\x00\x01\x00\x00\x00\x06\xff\x00\x00\x80\x00\xff\x80\x03\x01\x00\x01\x00\x00"));
    AddSample(target, "wbmp", "type0-9x2", Literal("\x00\x00\x09\x02\x55\x00\xaa\x80"));
    AddSample(target, "farbfeld", "rgba16", Literal("farbfeld\x00\x00\x00\x02\x00\x00\x00\x01\xff\xff\x00\x00\x80\x80\xff\xff\x12\x34\x56\x78\x9a\xbc\x7f\xff"));
}
