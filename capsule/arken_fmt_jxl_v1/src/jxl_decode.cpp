#include "internal.hpp"
#include <arken_jxl_srgb.h>
#include <jxl/cms.h>
#include <jxl/decode.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <new>

namespace arken::fmt::jxl {
namespace {
struct Destroy { void operator()(JxlDecoder* decoder) const noexcept { JxlDecoderDestroy(decoder); } };
bool Ok(JxlDecoderStatus status) noexcept { return status == JXL_DEC_SUCCESS; }
constexpr float displayPeak = 255.0f; // cd/m2: libjxl's nominal standard-range white

bool IsSrgb(const JxlColorEncoding& c) noexcept {
    return c.transfer_function == JXL_TRANSFER_FUNCTION_SRGB && c.white_point == JXL_WHITE_POINT_D65
        && (c.color_space == JXL_COLOR_SPACE_GRAY || (c.color_space == JXL_COLOR_SPACE_RGB && c.primaries == JXL_PRIMARIES_SRGB));
}
bool IsHdr(const JxlColorEncoding& c) noexcept {
    return c.transfer_function == JXL_TRANSFER_FUNCTION_PQ || c.transfer_function == JXL_TRANSFER_FUNCTION_HLG;
}

// Rows of samples in the image's own colour space -> sRGB floats, through libjxl's colour management.
class ToSrgb {
public:
    static constexpr std::size_t span = 1024;
    ToSrgb() = default;
    ToSrgb(const ToSrgb&) = delete;
    ToSrgb& operator=(const ToSrgb&) = delete;
    ~ToSrgb() { if (transform_) cms_->destroy(transform_); }
    bool open(const std::vector<std::uint8_t>& icc, const JxlColorEncoding& encoding, std::size_t channels, float intensity) {
        cms_ = JxlGetDefaultCms();
        channels_ = channels;
        srgb_ = ArkenJxlSrgbProfile();
        source_ = icc;
        if (!cms_ || srgb_.empty() || source_.empty()) return false;
        JxlColorProfile input{}, output{};
        input.icc.data = source_.data();
        input.icc.size = source_.size();
        input.color_encoding = encoding;
        input.num_channels = channels;
        output.icc.data = srgb_.data();
        output.icc.size = srgb_.size();
        output.color_encoding.color_space = JXL_COLOR_SPACE_RGB;
        output.color_encoding.white_point = JXL_WHITE_POINT_D65;
        output.color_encoding.primaries = JXL_PRIMARIES_SRGB;
        output.color_encoding.transfer_function = JXL_TRANSFER_FUNCTION_SRGB;
        output.color_encoding.rendering_intent = JXL_RENDERING_INTENT_RELATIVE;
        output.num_channels = 3;
        transform_ = cms_->init(cms_->init_data, 1, span, &input, &output, intensity);
        return transform_ != nullptr;
    }
    [[nodiscard]] bool active() const noexcept { return transform_ != nullptr; }
    [[nodiscard]] std::size_t channels() const noexcept { return channels_; }
    [[nodiscard]] float* source() noexcept { return cms_->get_src_buf(transform_, 0); }
    [[nodiscard]] const float* run(std::size_t count) noexcept {
        float* target = cms_->get_dst_buf(transform_, 0);
        return cms_->run(transform_, 0, source(), target, count) ? target : nullptr;
    }

private:
    const JxlCmsInterface* cms_ = nullptr;
    std::size_t channels_ = 3;
    std::vector<std::uint8_t> srgb_, source_;
    void* transform_ = nullptr;
};

struct Sink {
    ToSrgb transform;
    std::array<float, ToSrgb::span * 3> straight{};
    std::uint8_t* rgba = nullptr;
    std::size_t width = 0, height = 0;
    const float* black = nullptr; // CMYK only: the K plane
    bool premultiplied = false, countClamped = false, failed = false;
    std::uint64_t clamped = 0, delivered = 0;

    std::uint8_t quantize(float value) noexcept {
        if (value >= 0.0f && value <= 1.0f) return static_cast<std::uint8_t>(value * 255.0f + 0.5f);
        if (countClamped) ++clamped;
        return value > 1.0f ? 255 : 0; // negative and not-a-number samples become 0
    }
    // `pixels` holds `count` interleaved RGBA floats starting at column x of row y.
    void put(std::size_t x, std::size_t y, std::size_t count, const float* pixels) noexcept {
        if (failed) return;
        if (y >= height || x > width || count > width - x) { failed = true; return; }
        delivered += count;
        std::uint8_t* out = rgba + (y * width + x) * 4;
        while (count) {
            const std::size_t part = std::min(count, ToSrgb::span);
            const float* colour = pixels;
            std::size_t stride = 4;
            if (premultiplied) {
                for (std::size_t i = 0; i < part; ++i) {
                    const float scale = divisor(pixels[i * 4 + 3]);
                    for (std::size_t c = 0; c < 3; ++c) straight[i * 3 + c] = pixels[i * 4 + c] / scale;
                }
                colour = straight.data();
                stride = 3;
            }
            if (transform.active()) {
                float* in = transform.source();
                const std::size_t channels = transform.channels();
                for (std::size_t i = 0; i < part; ++i) {
                    const std::size_t shared = std::min<std::size_t>(channels, 3);
                    for (std::size_t c = 0; c < shared; ++c) in[i * channels + c] = finite(colour[i * stride + c]);
                    if (channels == 4) in[i * 4 + 3] = finite(black[y * width + x + i]);
                }
                colour = transform.run(part);
                if (!colour) { failed = true; return; }
                stride = 3;
            }
            for (std::size_t i = 0; i < part; ++i, out += 4) {
                for (std::size_t c = 0; c < 3; ++c) out[c] = quantize(colour[i * stride + c]);
                out[3] = quantize(pixels[i * 4 + 3]);
            }
            pixels += part * 4;
            x += part;
            count -= part;
        }
    }
    // libjxl's own division would turn colour under zero alpha into white; it is kept as stored here.
    static float divisor(float alpha) noexcept { return alpha > 1.0f / 65536 ? alpha : 1.0f; }
    static float finite(float value) noexcept { return std::isfinite(value) ? value : 0.0f; }
    static void Row(void* opaque, std::size_t x, std::size_t y, std::size_t count, const void* pixels) noexcept {
        static_cast<Sink*>(opaque)->put(x, y, count, static_cast<const float*>(pixels));
    }
};

// libjxl applies the stored orientation but then reports the identity, so it is read from the
// image header here (SizeHeader, then the start of ImageMetadata). Only used for the report.
bool Oriented(std::span<const std::byte> stream) noexcept {
    std::size_t at = 16; // after the signature
    const auto bits = [&](unsigned count) {
        std::uint32_t value = 0;
        for (unsigned i = 0; i < count; ++i, ++at)
            if (at / 8 < stream.size()) value |= (std::to_integer<std::uint32_t>(stream[at / 8]) >> (at % 8) & 1u) << i;
        return value;
    };
    const bool small = bits(1) != 0;
    const auto length = [&] {
        constexpr unsigned widths[] = {9, 13, 18, 30};
        if (small) bits(5);
        else bits(widths[bits(2)]);
    };
    length();
    if (bits(3) == 0) length();
    const bool defaults = bits(1) != 0;
    return !defaults && bits(1) != 0 && bits(3) != 0;
}

struct Session {
    std::unique_ptr<JxlDecoder, Destroy> decoder;
    JxlBasicInfo basic{};
};

DecodeResult Run(std::span<const std::byte> source, const DecodeOptions& options, const Limits& limits, detail::Budget& budget) {
    DecodeResult result;
    const auto fail = [&](Error error) {
        DecodeResult failed;
        failed.error = budget.exceeded() != Error::none ? budget.exceeded() : error;
        return failed;
    };
    if (source.size() > limits.maximumSourceBytes) return fail(Error::source_limit);
    const auto container = detail::ReadContainer(source);
    if (container.error != Error::none) return fail(container.error);
    auto& info = result.info;
    info.container = container.boxed;
    info.metadataBoxesDropped = container.metadataBoxes;
    info.jpegReconstructionDropped = container.jpegReconstruction;

    const auto manager = budget.manager();
    Session session;
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(container.codestream.data());
    // Creates a decoder and reads up to the colour encoding; the limits are checked on the way.
    const auto open = [&](float intensity) -> Error {
        session.decoder.reset(JxlDecoderCreate(&manager));
        auto* decoder = session.decoder.get();
        if (!decoder) return Error::memory_limit;
        if (!Ok(JxlDecoderSubscribeEvents(decoder, JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING | JXL_DEC_FRAME | JXL_DEC_FULL_IMAGE))
            || (intensity > 0 && !Ok(JxlDecoderSetDesiredIntensityTarget(decoder, intensity)))
            || !Ok(JxlDecoderSetInput(decoder, bytes, container.codestream.size())))
            return Error::corrupt;
        auto status = JxlDecoderProcessInput(decoder);
        if (status == JXL_DEC_NEED_MORE_INPUT) return Error::truncated;
        if (status != JXL_DEC_BASIC_INFO || !Ok(JxlDecoderGetBasicInfo(decoder, &session.basic))) return Error::corrupt;
        const auto& basic = session.basic;
        if (!basic.xsize || !basic.ysize) return Error::corrupt;
        if (basic.xsize > limits.maximumDimension || basic.ysize > limits.maximumDimension) return Error::dimension_limit;
        const std::uint64_t pixels = std::uint64_t(basic.xsize) * basic.ysize;
        if (pixels > limits.maximumPixels) return Error::pixel_limit;
        const std::uint64_t scaled = limits.workBytesPerPixel && pixels > UINT64_MAX / limits.workBytesPerPixel
            ? UINT64_MAX : pixels * limits.workBytesPerPixel;
        budget.setTotal(scaled > UINT64_MAX - limits.workBaseBytes ? limits.maximumTotalWorkBytes
            : std::min(limits.workBaseBytes + scaled, limits.maximumTotalWorkBytes));
        status = JxlDecoderProcessInput(decoder);
        if (status == JXL_DEC_NEED_MORE_INPUT) return Error::truncated;
        return status == JXL_DEC_COLOR_ENCODING ? Error::none : Error::corrupt;
    };
    if (const auto error = open(0); error != Error::none) return fail(error);

    const float originalPeak = session.basic.intensity_target;
    const std::size_t colourChannels = session.basic.num_color_channels;
    info.xyb = !session.basic.uses_original_profile;
    info.bitsPerSample = session.basic.bits_per_sample;
    info.floatSamples = session.basic.exponent_bits_per_sample != 0;
    info.orientationApplied = Oriented(container.codestream);
    info.previewDropped = session.basic.have_preview != JXL_FALSE;

    // Extra channels: the first alpha is delivered with the colour, spot colours are rendered, K joins CMY.
    std::uint32_t blackIndex = 0;
    bool black = false, alpha = false;
    for (std::uint32_t i = 0; i < session.basic.num_extra_channels; ++i) {
        JxlExtraChannelInfo extra;
        if (!Ok(JxlDecoderGetExtraChannelInfo(session.decoder.get(), i, &extra))) return fail(Error::corrupt);
        if (extra.type == JXL_CHANNEL_ALPHA && !alpha) alpha = true;
        else if (extra.type == JXL_CHANNEL_SPOT_COLOR) ++info.spotChannels;
        else if (extra.type == JXL_CHANNEL_BLACK && !black) { black = true; blackIndex = i; }
        else ++info.extraChannelsDropped;
    }

    // The colour space the samples will be delivered in: enumerated, or an ICC profile that
    // libjxl may still recognise as an enumerated one.
    JxlColorEncoding original{}, encoding{};
    const auto* cms = JxlGetDefaultCms();
    std::vector<std::uint8_t> icc;
    const auto profile = [&](JxlColorProfileTarget target) {
        std::size_t size = 0;
        icc.clear();
        if (!Ok(JxlDecoderGetICCProfileSize(session.decoder.get(), target, &size)) || !size) return false;
        icc.resize(size);
        return Ok(JxlDecoderGetColorAsICCProfile(session.decoder.get(), target, icc.data(), icc.size()));
    };
    const auto recognised = [&](JxlColorEncoding& out, bool& cmyk) {
        JXL_BOOL four = JXL_FALSE;
        if (icc.empty() || !cms->set_fields_from_icc(cms->set_fields_data, icc.data(), icc.size(), &out, &four)) return false;
        cmyk = four != JXL_FALSE;
        return true;
    };
    bool cmyk = false, toneMap = false;
    if (Ok(JxlDecoderGetColorAsEncodedProfile(session.decoder.get(), JXL_COLOR_PROFILE_TARGET_ORIGINAL, &original))) {
        info.colour = IsSrgb(original) ? Colour::srgb : Colour::enumerated;
        if (IsHdr(original)) {
            if (!options.toneMap) return fail(Error::hdr_unsupported);
            toneMap = true;
        }
    } else {
        info.colour = Colour::icc;
        // An unusable profile only matters when the samples are stored in it (see below).
        if (profile(JXL_COLOR_PROFILE_TARGET_ORIGINAL) && recognised(original, cmyk) && IsHdr(original))
            return fail(Error::hdr_unsupported);
    }
    const float peak = toneMap ? std::min(displayPeak, originalPeak) : originalPeak;
    if (toneMap) {
        // libjxl maps PQ while decoding. HLG samples must arrive as stored: libjxl does not map HLG to HLG, and
        // with another peak set it would return a signal already rendered for the original display. The OOTF for
        // `peak` is then applied once, by the colour conversion below.
        if (original.transfer_function == JXL_TRANSFER_FUNCTION_PQ)
            if (const auto error = open(peak); error != Error::none) return fail(error);
        info.toneMapped = true;
    }
    if (info.xyb) {
        cmyk = false; // XYB samples are delivered as RGB or gray whatever the original profile was
        // Samples whose original space libjxl cannot write would arrive as linear sRGB; ask for sRGB.
        // An original linear space is kept: associated alpha must be divided out in that space.
        JxlColorEncoding delivered{};
        if (!Ok(JxlDecoderGetColorAsEncodedProfile(session.decoder.get(), JXL_COLOR_PROFILE_TARGET_DATA, &delivered))
            || info.colour == Colour::icc || delivered.transfer_function != original.transfer_function) {
            JxlColorEncoding srgb{};
            srgb.color_space = colourChannels == 1 ? JXL_COLOR_SPACE_GRAY : JXL_COLOR_SPACE_RGB;
            srgb.white_point = JXL_WHITE_POINT_D65;
            srgb.primaries = JXL_PRIMARIES_SRGB;
            srgb.transfer_function = JXL_TRANSFER_FUNCTION_SRGB;
            srgb.rendering_intent = JXL_RENDERING_INTENT_RELATIVE;
            if (!Ok(JxlDecoderSetOutputColorProfile(session.decoder.get(), &srgb, nullptr, 0))) return fail(Error::unsupported_color_space);
        }
    }
    bool direct = false;
    if (Ok(JxlDecoderGetColorAsEncodedProfile(session.decoder.get(), JXL_COLOR_PROFILE_TARGET_DATA, &encoding))) {
        direct = IsSrgb(encoding);
        if (!direct && (encoding.color_space == JXL_COLOR_SPACE_XYB || encoding.color_space == JXL_COLOR_SPACE_UNKNOWN
            || encoding.transfer_function == JXL_TRANSFER_FUNCTION_UNKNOWN || !profile(JXL_COLOR_PROFILE_TARGET_DATA)))
            return fail(Error::unsupported_color_space);
    } else {
        if (!profile(JXL_COLOR_PROFILE_TARGET_DATA)) return fail(Error::unsupported_color_space);
        if (!recognised(encoding, cmyk)) return fail(Error::color_transform_failed);
        direct = !cmyk && IsSrgb(encoding);
    }
    if (cmyk) info.colour = Colour::cmyk;
    if (cmyk != black) {
        // K without a CMYK profile is an extra channel of unknown meaning; CMYK without K has no black plane.
        if (cmyk) return fail(Error::unsupported_color_space);
        ++info.extraChannelsDropped;
    }
    const bool gray = encoding.color_space == JXL_COLOR_SPACE_GRAY;
    if (gray != (colourChannels == 1) && !info.xyb) return fail(Error::unsupported_color_space);

    Sink sink;
    if (!direct && !sink.transform.open(icc, encoding, cmyk ? 4 : gray ? 1 : 3, peak)) return fail(Error::color_transform_failed);
    auto& image = result.image;
    image.width = session.basic.xsize;
    image.height = session.basic.ysize;
    image.sourceBitsPerChannel = static_cast<std::uint8_t>(std::min<std::uint32_t>(session.basic.bits_per_sample, 255));
    sink.premultiplied = alpha && session.basic.alpha_premultiplied != JXL_FALSE;
    sink.width = image.width;
    sink.height = image.height;
    sink.countClamped = info.floatSamples && !info.xyb;
    const std::size_t pixels = sink.width * sink.height;
    std::vector<float> cmy, k;
    if (cmyk && pixels * 20 > limits.maximumWorkBytes) return fail(Error::memory_limit);

    auto* decoder = session.decoder.get();
    const JxlPixelFormat format = {4, JXL_TYPE_FLOAT, JXL_NATIVE_ENDIAN, 0};
    std::uint64_t frames = 0;
    bool finished = false;
    for (;;) {
        const auto status = JxlDecoderProcessInput(decoder);
        if (status == JXL_DEC_FRAME) {
            if (++frames > limits.maximumFrames) return fail(Error::frame_limit);
        } else if (status == JXL_DEC_NEED_IMAGE_OUT_BUFFER) {
            if (frames > 1) {
                // Later animation frames are walked, not decoded: they are counted and their extents checked.
                if (!Ok(JxlDecoderSkipCurrentFrame(decoder))) return fail(Error::corrupt);
                continue;
            }
            if (!image.rgba8.empty()) return fail(Error::corrupt);
            image.rgba8.resize(pixels * 4);
            sink.rgba = image.rgba8.data();
            if (cmyk) {
                cmy.resize(pixels * 4);
                k.resize(pixels);
                const JxlPixelFormat plane = {1, JXL_TYPE_FLOAT, JXL_NATIVE_ENDIAN, 0};
                if (!Ok(JxlDecoderSetImageOutBuffer(decoder, &format, cmy.data(), cmy.size() * sizeof(float)))
                    || !Ok(JxlDecoderSetExtraChannelBuffer(decoder, &plane, k.data(), k.size() * sizeof(float), blackIndex)))
                    return fail(Error::corrupt);
            } else if (!Ok(JxlDecoderSetImageOutCallback(decoder, &format, &Sink::Row, &sink))) return fail(Error::corrupt);
        } else if (status == JXL_DEC_FULL_IMAGE) {
            if (cmyk) {
                sink.black = k.data();
                for (std::size_t y = 0; y < sink.height; ++y) sink.put(0, y, sink.width, cmy.data() + y * sink.width * 4);
            }
            if (sink.failed) return fail(Error::color_transform_failed);
            if (sink.delivered != pixels) return fail(Error::corrupt);
            finished = true;
        } else if (status == JXL_DEC_SUCCESS) break;
        else if (status == JXL_DEC_NEED_MORE_INPUT) return fail(Error::truncated);
        else return fail(Error::corrupt);
    }
    if (!finished || !frames) return fail(Error::corrupt);
    info.trailingBytes = JxlDecoderReleaseInput(decoder);
    info.frames = frames;
    info.clampedSamples = sink.clamped;
    image.frameCount = static_cast<std::uint32_t>(std::min<std::uint64_t>(frames, UINT32_MAX));
    return result;
}
}

DecodeResult Decode(std::span<const std::byte> source, const DecodeOptions& options, const Limits& limits) noexcept {
    const auto failed = [](Error error) { DecodeResult result; result.error = error; return result; };
    detail::Budget budget(limits.maximumWorkBytes, limits.workBaseBytes);
    try {
        return Run(source, options, limits, budget);
    } catch (const std::bad_alloc&) {
        return failed(Error::memory_limit);
    } catch (...) {
        return failed(Error::corrupt);
    }
}
} // namespace arken::fmt::jxl
