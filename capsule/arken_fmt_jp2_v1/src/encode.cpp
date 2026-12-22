#include "codec.hpp"

namespace arken::fmt::jp2 {
namespace {
using namespace detail;
void Put(std::vector<std::byte>& out, std::uint32_t value, int bytes) {
    for (int shift = bytes * 8 - 8; shift >= 0; shift -= 8) out.push_back(static_cast<std::byte>((value >> shift) & 0xff));
}
void Put(std::vector<std::byte>& out, std::string_view tag) {
    for (const char c : tag) out.push_back(static_cast<std::byte>(c));
}
// Everything before the codestream: signature, file type, header and the jp2c box header.
std::vector<std::byte> Header(std::uint32_t width, std::uint32_t height, std::uint32_t components, std::uint32_t codestreamBytes) {
    const bool gray = components <= 2, alpha = components == 2 || components == 4;
    const std::uint32_t colours = gray ? 1 : 3, definitions = alpha ? 8 + 2 + 6 * components : 0;
    std::vector<std::byte> out;
    Put(out, 12, 4); Put(out, "jP  "); Put(out, 0x0d0a870a, 4);
    Put(out, 20, 4); Put(out, "ftypjp2 "); Put(out, 0, 4); Put(out, "jp2 ");
    Put(out, 8 + 22 + 15 + definitions, 4); Put(out, "jp2h");
    Put(out, 22, 4); Put(out, "ihdr"); Put(out, height, 4); Put(out, width, 4); Put(out, components, 2);
    Put(out, 7, 1); Put(out, 7, 1); Put(out, 0, 2); // 8-bit unsigned, JPEG 2000, colour space known, no rights box
    Put(out, 15, 4); Put(out, "colr"); Put(out, 1, 1); Put(out, 0, 2); Put(out, gray ? 17 : 16, 4);
    if (alpha) {
        Put(out, definitions, 4); Put(out, "cdef"); Put(out, components, 2);
        for (std::uint32_t c = 0; c < colours; ++c) { Put(out, c, 2); Put(out, 0, 2); Put(out, c + 1, 2); }
        Put(out, colours, 2); Put(out, 1, 2); Put(out, 0, 2);
    }
    Put(out, codestreamBytes, 4); Put(out, "jp2c");
    return out;
}
} // namespace

EncodeResult Encode(const arken::image::v1::Image& image, const EncodeOptions& options, const Limits& limits) noexcept {
    EncodeResult result;
    const auto fail = [&](Error error) {
        result = {};
        result.error = error;
        return result;
    };
    try {
        if (image.width == 0 || image.height == 0) return fail(Error::invalid_image);
        if (image.width > limits.maximumDimension || image.height > limits.maximumDimension) return fail(Error::dimension_limit);
        const std::uint64_t pixels = std::uint64_t(image.width) * image.height;
        if (pixels > limits.maximumPixels) return fail(Error::pixel_limit);
        if (image.rgba8.size() != pixels * 4) return fail(Error::invalid_image);
        const bool lossy = options.quality || options.rate;
        if ((options.quality && options.rate) || (options.quality && (options.quality < 20 || options.quality > 100))
            || (options.rate && (options.rate < 2 || options.rate > 1000))) return fail(Error::invalid_options);

        bool gray = true, alpha = false;
        for (std::size_t i = 0; i < image.rgba8.size(); i += 4) {
            gray = gray && image.rgba8[i] == image.rgba8[i + 1] && image.rgba8[i] == image.rgba8[i + 2];
            alpha = alpha || image.rgba8[i + 3] != 255;
        }
        const std::uint32_t colours = gray ? 1 : 3, components = colours + alpha;

        std::array<opj_image_cmptparm_t, 4> layout{};
        for (auto& component : layout) {
            component.dx = component.dy = 1;
            component.w = image.width;
            component.h = image.height;
            component.prec = 8;
        }
        CodecImage planes(opj_image_create(components, layout.data(), gray ? OPJ_CLRSPC_GRAY : OPJ_CLRSPC_SRGB));
        if (!planes) return fail(Error::allocation_failed);
        planes->x1 = image.width;
        planes->y1 = image.height;
        for (std::uint32_t c = 0; c < components; ++c) {
            const std::size_t offset = c < colours ? c : 3;
            auto* data = planes->comps[c].data;
            for (std::size_t i = 0; i < pixels; ++i) data[i] = image.rgba8[i * 4 + offset];
        }

        opj_cparameters_t parameters;
        opj_set_default_encoder_parameters(&parameters);
        char comment[] = "arken-fmt-jp2-v1";
        parameters.cp_comment = comment;
        parameters.tcp_numlayers = 1;
        parameters.irreversible = lossy;
        parameters.tcp_mct = colours == 3; // colour transform on the first three components
        // Each decomposition halves the image; the codec refuses more levels than it has.
        parameters.numresolution = 1;
        while (parameters.numresolution < 6 && (std::min(image.width, image.height) >> parameters.numresolution)) ++parameters.numresolution;
        if (options.quality) {
            parameters.cp_fixed_quality = 1;
            parameters.tcp_distoratio[0] = static_cast<float>(options.quality);
        } else {
            parameters.cp_disto_alloc = 1;
            parameters.tcp_rates[0] = static_cast<float>(options.rate); // 0: lossless
        }

        Sink sink;
        // Room for the container is reserved first, so the limit covers the whole file.
        const std::uint64_t overhead = options.container ? Header(1, 1, components, 0).size() : 0;
        if (limits.maximumOutputBytes < overhead) return fail(Error::output_limit);
        sink.limit = std::min<std::uint64_t>(limits.maximumOutputBytes - overhead, 0xfffffff7u);
        Diagnostics diagnostics;
        Codec codec(opj_create_compress(OPJ_CODEC_J2K));
        Stream writer(opj_stream_create(OPJ_J2K_STREAM_CHUNK_SIZE, OPJ_FALSE));
        if (!codec || !writer) return fail(Error::allocation_failed);
        Observe(codec.get(), diagnostics);
        opj_stream_set_user_data(writer.get(), &sink, nullptr);
        opj_stream_set_write_function(writer.get(), WriteSink);
        opj_stream_set_skip_function(writer.get(), SkipSink);
        opj_stream_set_seek_function(writer.get(), SeekSink);
        const bool encoded = opj_setup_encoder(codec.get(), &parameters, planes.get())
            && opj_start_compress(codec.get(), planes.get(), writer.get())
            && opj_encode(codec.get(), writer.get()) && opj_end_compress(codec.get(), writer.get());
        writer.reset();
        if (sink.exceeded) return fail(Error::output_limit);
        if (sink.allocationFailed) return fail(Error::allocation_failed);
        if (!encoded || sink.bytes.empty()) return fail(Error::codec_failure);
        if (options.container) {
            result.bytes = Header(image.width, image.height, components, static_cast<std::uint32_t>(sink.bytes.size() + 8));
            result.bytes.insert(result.bytes.end(), sink.bytes.begin(), sink.bytes.end());
        } else result.bytes = std::move(sink.bytes);
        result.components = components;
        return result;
    } catch (const std::bad_alloc&) { return fail(Error::allocation_failed);
    } catch (...) { return fail(Error::codec_failure); }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::source_limit: return "source_limit";
    case Error::wrong_magic: return "wrong_magic";
    case Error::truncated: return "truncated";
    case Error::invalid_container: return "invalid_container";
    case Error::invalid_codestream: return "invalid_codestream";
    case Error::missing_tiles: return "missing_tiles";
    case Error::dimension_limit: return "dimension_limit";
    case Error::pixel_limit: return "pixel_limit";
    case Error::complexity_limit: return "complexity_limit";
    case Error::component_limit: return "component_limit";
    case Error::unsupported_bit_depth: return "unsupported_bit_depth";
    case Error::unsupported_compression: return "unsupported_compression";
    case Error::missing_codestream: return "missing_codestream";
    case Error::fragmented_codestream: return "fragmented_codestream";
    case Error::multiple_codestreams: return "multiple_codestreams";
    case Error::unsupported_composition: return "unsupported_composition";
    case Error::invalid_palette: return "invalid_palette";
    case Error::invalid_channel_definition: return "invalid_channel_definition";
    case Error::unsupported_channels: return "unsupported_channels";
    case Error::unsupported_cmyk: return "unsupported_cmyk";
    case Error::unsupported_lab: return "unsupported_lab";
    case Error::unsupported_colour_space: return "unsupported_colour_space";
    case Error::colour_channel_mismatch: return "colour_channel_mismatch";
    case Error::invalid_icc_profile: return "invalid_icc_profile";
    case Error::icc_profile_limit: return "icc_profile_limit";
    case Error::unsupported_icc_profile: return "unsupported_icc_profile";
    case Error::codec_failure: return "codec_failure";
    case Error::allocation_failed: return "allocation_failed";
    case Error::invalid_image: return "invalid_image";
    case Error::invalid_options: return "invalid_options";
    case Error::output_limit: return "output_limit";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "JPEG 2000 image converted.";
    case Error::source_limit: return "The JPEG 2000 file is larger than this conversion admits.";
    case Error::wrong_magic: return "The file is neither a JPEG 2000 container nor a JPEG 2000 codestream.";
    case Error::truncated: return "The JPEG 2000 file is truncated.";
    case Error::invalid_container: return "The JPEG 2000 container boxes are inconsistent.";
    case Error::invalid_codestream: return "The JPEG 2000 codestream headers are inconsistent.";
    case Error::missing_tiles: return "The JPEG 2000 codestream does not hold every tile of the image.";
    case Error::dimension_limit: return "The image is wider or taller than this conversion admits.";
    case Error::pixel_limit: return "The image has more pixels than this conversion admits.";
    case Error::complexity_limit: return "The codestream declares more precincts, code-blocks or packets than this conversion admits.";
    case Error::component_limit: return "The image has more than four components or channels.";
    case Error::unsupported_bit_depth: return "Only samples of 1 to 16 bits are supported.";
    case Error::unsupported_compression: return "The container declares a compression type other than JPEG 2000.";
    case Error::missing_codestream: return "The JPEG 2000 container holds no codestream.";
    case Error::fragmented_codestream: return "The JPX file stores its codestream in fragments, which is not supported.";
    case Error::multiple_codestreams: return "The JPX file holds several codestreams; only single-image files are supported.";
    case Error::unsupported_composition: return "The JPX file composes several layers; only single-image files are supported.";
    case Error::invalid_palette: return "The palette or its component mapping is inconsistent.";
    case Error::invalid_channel_definition: return "The channel definitions are inconsistent.";
    case Error::unsupported_channels: return "The image has several opacity channels or opacity for single colours, which is not supported.";
    case Error::unsupported_cmyk: return "CMYK, CMY and YCCK JPEG 2000 images are not supported.";
    case Error::unsupported_lab: return "CIELab JPEG 2000 images are not supported.";
    case Error::unsupported_colour_space: return "The enumerated colour space is not sRGB, grayscale or sYCC.";
    case Error::colour_channel_mismatch: return "The number of colour channels does not match the colour space.";
    case Error::invalid_icc_profile: return "The embedded ICC profile is malformed.";
    case Error::icc_profile_limit: return "The embedded ICC profile is larger than this conversion admits.";
    case Error::unsupported_icc_profile: return "The embedded ICC profile is of a kind that cannot be converted to sRGB.";
    case Error::codec_failure: return "The JPEG 2000 image data is damaged or incomplete.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    case Error::invalid_image: return "The image is empty or inconsistent with its dimensions.";
    case Error::invalid_options: return "Give either quality (20 to 100 dB) or rate (2 to 1000), not both.";
    case Error::output_limit: return "The JPEG 2000 output is larger than this conversion admits.";
    }
    return "JPEG 2000 conversion failed.";
}
} // namespace arken::fmt::jp2
