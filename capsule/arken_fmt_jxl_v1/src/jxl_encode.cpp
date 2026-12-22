#include "internal.hpp"
#include <jxl/encode.h>
#include <algorithm>
#include <memory>
#include <new>

namespace arken::fmt::jxl {
namespace {
struct Destroy { void operator()(JxlEncoder* encoder) const noexcept { JxlEncoderDestroy(encoder); } };
bool Ok(JxlEncoderStatus status) noexcept { return status == JXL_ENC_SUCCESS; }
}

EncodeResult Encode(const arken::image::v1::Image& image, const EncodeOptions& options, const Limits& limits) noexcept {
    detail::Budget budget(limits.maximumWorkBytes, UINT64_MAX);
    const auto fail = [&](Error error) {
        EncodeResult failed;
        failed.error = budget.exceeded() != Error::none ? budget.exceeded() : error;
        return failed;
    };
    try {
        const std::uint64_t pixels = std::uint64_t(image.width) * image.height;
        if (!pixels) return fail(Error::invalid_image);
        if (image.width > limits.maximumDimension || image.height > limits.maximumDimension) return fail(Error::dimension_limit);
        if (pixels > limits.maximumPixels) return fail(Error::pixel_limit);
        if (image.rgba8.size() != pixels * 4) return fail(Error::invalid_image);
        const bool lossless = options.distance == 0.0f;
        if (!(options.distance >= 0.0f && options.distance <= 25.0f) || options.effort < 1 || options.effort > 9)
            return fail(Error::invalid_options);
        bool alpha = false;
        for (std::size_t i = 3; i < image.rgba8.size() && !alpha; i += 4) alpha = image.rgba8[i] != 255;
        // An opaque image is stored without an alpha channel and reads back as opaque.
        std::vector<std::uint8_t> opaque;
        if (!alpha) {
            opaque.resize(static_cast<std::size_t>(pixels * 3));
            for (std::size_t i = 0; i < pixels; ++i) std::copy_n(image.rgba8.data() + i * 4, 3, opaque.data() + i * 3);
        }
        const auto& samples = alpha ? image.rgba8 : opaque;

        const auto manager = budget.manager();
        const std::unique_ptr<JxlEncoder, Destroy> encoder(JxlEncoderCreate(&manager));
        if (!encoder) return fail(Error::encoder_failed);
        JxlBasicInfo info;
        JxlEncoderInitBasicInfo(&info);
        info.xsize = image.width;
        info.ysize = image.height;
        info.bits_per_sample = 8;
        info.num_color_channels = 3;
        info.num_extra_channels = alpha ? 1 : 0;
        info.alpha_bits = alpha ? 8 : 0;
        info.uses_original_profile = lossless ? JXL_TRUE : JXL_FALSE;
        if (!Ok(JxlEncoderSetBasicInfo(encoder.get(), &info))) return fail(Error::encoder_failed);
        JxlColorEncoding srgb;
        JxlColorEncodingSetToSRGB(&srgb, JXL_FALSE);
        if (!Ok(JxlEncoderSetColorEncoding(encoder.get(), &srgb))) return fail(Error::encoder_failed);
        auto* settings = JxlEncoderFrameSettingsCreate(encoder.get(), nullptr);
        if (!settings) return fail(Error::encoder_failed);
        // Colour under fully transparent pixels is kept in the lossless mode.
        if (!Ok(JxlEncoderFrameSettingsSetOption(settings, JXL_ENC_FRAME_SETTING_EFFORT, options.effort))
            || !Ok(JxlEncoderSetFrameDistance(settings, options.distance))
            || !Ok(JxlEncoderSetFrameLossless(settings, lossless ? JXL_TRUE : JXL_FALSE))
            || (lossless && !Ok(JxlEncoderFrameSettingsSetOption(settings, JXL_ENC_FRAME_SETTING_KEEP_INVISIBLE, 1)))
            || (alpha && !Ok(JxlEncoderSetExtraChannelDistance(settings, 0, 0.0f)))
            // At large distances libjxl halves the resolution, and that of every extra channel with it.
            || (alpha && !Ok(JxlEncoderFrameSettingsSetOption(settings, JXL_ENC_FRAME_SETTING_RESAMPLING, 1))))
            return fail(Error::encoder_failed);
        const JxlPixelFormat format = {alpha ? 4u : 3u, JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, 0};
        if (!Ok(JxlEncoderAddImageFrame(settings, &format, samples.data(), samples.size()))) return fail(Error::encoder_failed);
        JxlEncoderCloseInput(encoder.get());

        EncodeResult result;
        result.alphaStored = alpha;
        std::size_t used = 0;
        for (;;) {
            if (used >= limits.maximumOutputBytes) return fail(Error::output_limit);
            const std::uint64_t grown = std::max<std::uint64_t>(65536, std::uint64_t(used) * 2);
            result.bytes.resize(static_cast<std::size_t>(std::min(grown, limits.maximumOutputBytes)));
            auto* next = reinterpret_cast<std::uint8_t*>(result.bytes.data()) + used;
            std::size_t available = result.bytes.size() - used;
            const auto status = JxlEncoderProcessOutput(encoder.get(), &next, &available);
            const std::size_t before = used;
            used = result.bytes.size() - available;
            if (status == JXL_ENC_SUCCESS) break;
            if (status != JXL_ENC_NEED_MORE_OUTPUT) return fail(Error::encoder_failed);
            // libjxl asks for at least 32 free bytes; with the limit reached there is no more room to give.
            if (used == before && result.bytes.size() >= limits.maximumOutputBytes) return fail(Error::output_limit);
        }
        result.bytes.resize(used);
        return result;
    } catch (const std::bad_alloc&) {
        return fail(Error::memory_limit);
    } catch (...) {
        return fail(Error::encoder_failed);
    }
}
} // namespace arken::fmt::jxl
