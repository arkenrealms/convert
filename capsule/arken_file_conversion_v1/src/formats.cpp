#include "arken_file_conversion_v1/formats.hpp"
#include "arken_file_conversion_v1/audio.hpp"
#include "arken_file_conversion_v1/documents.hpp"
#include "arken_file_conversion_v1/markup.hpp"
#include "arken_file_conversion_v1/tables.hpp"
#include "format_sniffers.hpp"
#include <algorithm>
#include <array>
#include <limits>

namespace arken::file_conversion::v1::registry {
namespace {
constexpr std::uint64_t MiB = 1024ull * 1024ull;
constexpr Limits Row(std::uint64_t source, std::uint64_t output, std::uint64_t model, std::uint64_t items = Limits{}.maximumItems) {
    return Limits{source, output, model, items};
}
// The one table of per-family limits. Image and audio models are bounded by the owners' pixel
// and sample budgets (four bytes each).
constexpr std::array<FamilyLimitsRow, 10> familyLimits{{
    {"image", Row(registryImageSourceBytes, registryImageOutputBytes, registryImagePixels * 4)},
    {"audio", Row(maximumAudioSourceBytes, maximumAudioOutputBytes, maximumAudioSamples * 4)},
    {"document", Row(32 * MiB, 32 * MiB, 128 * MiB)},
    {"ebook", Row(32 * MiB, 32 * MiB, 128 * MiB)},
    {"table", Row(32 * MiB, 32 * MiB, 128 * MiB, maximumTableCells)},
    {"markup", Row(maximumMarkupSourceBytes, maximumMarkupOutputBytes, 64 * MiB)},
    {"subtitle", Row(maximumMarkupSourceBytes, maximumMarkupOutputBytes, 64 * MiB)},
    {"archive", Row(256 * MiB, 256 * MiB, 512 * MiB)},
    {"font", Row(32 * MiB, 32 * MiB, 64 * MiB)},
    {"", Limits{}}, // 64 MiB source and output
}};

std::string Number(std::uint64_t value) { return std::to_string(value); }
std::string Flag(bool value) { return value ? "true" : "false"; }
std::uint64_t Least(std::uint64_t a, std::uint64_t b) { return std::min(a, b); }
Decoded Misuse(std::string message) { return DecodeFailure("invalid_options", std::move(message)); }
Encoded Rejected(std::string message) { return EncodeFailure("invalid_options", std::move(message)); }
std::vector<std::byte> Raw(const std::string& text) {
    const auto* begin = reinterpret_cast<const std::byte*>(text.data());
    return {begin, begin + text.size()};
}
using Sniffer = bool (*)(Bytes);
void Format(Registry& target, std::string id, std::string name, std::string family, std::vector<std::string> extensions,
            std::string_view mediaType, Sniffer sniffer = nullptr) {
    FormatInfo info{std::move(id), std::move(name), std::move(family), std::move(extensions), std::string(mediaType), {}};
    if (sniffer) info.sniff = sniffer;
    target.addFormat(std::move(info));
}

// ---- Images ----
using ImageFormat = image::Format;
std::string_view Code(image::DecodeError error) noexcept {
    using E = image::DecodeError;
    switch (error) {
    case E::none: return "none";
    case E::input_too_large: return "source_limit";
    case E::truncated: return "truncated";
    case E::trailing_bytes: return "trailing_bytes";
    case E::wrong_magic: return "wrong_magic";
    case E::unsupported_content: return "unsupported_content";
    case E::unsupported_compression: return "unsupported_compression";
    case E::unsupported_alpha_depth: return "unsupported_alpha_depth";
    case E::invalid_dimensions: return "invalid_dimensions";
    case E::invalid_layout: return "invalid_layout";
    case E::resource_limit: return "limit_exceeded";
    case E::integer_overflow: return "integer_overflow";
    case E::allocation_failed: return "allocation_failed";
    case E::palette_required: return "palette_required";
    case E::invalid_palette: return "invalid_palette";
    case E::width_required: return "width_required";
    case E::selection_out_of_range: return "selection_out_of_range";
    case E::invalid_run: return "invalid_run";
    case E::embedded_jpeg: return "embedded_jpeg";
    }
    return "decode_failed";
}
std::string_view Code(image::EncodeError error) noexcept {
    using E = image::EncodeError;
    switch (error) {
    case E::none: return "none";
    case E::unsupported_format: return "unsupported_format";
    case E::invalid_dimensions: return "invalid_dimensions";
    case E::invalid_extent: return "invalid_extent";
    case E::invalid_options: return "invalid_options";
    case E::alpha_requires_matte: return "alpha_requires_matte";
    case E::output_limit: return "output_limit";
    case E::allocation_failed: return "allocation_failed";
    case E::encoding_failed: return "encoding_failed";
    }
    return "encode_failed";
}
// The size bound a source or model exceeded, naming the output format's own bound where it is smaller.
std::string ImageBound(ImageFormat format, bool output) {
    if (output && format == ImageFormat::ico)
        return "An ICO rendition holds at most " + Number(image::maximumIconDimension) + "x" + Number(image::maximumIconDimension) + " pixels; the image is not resized.";
    if (output && format == ImageFormat::webp)
        return "A WebP image holds at most " + Number(image::maximumWebpDimension) + " pixels per side.";
    const std::string avif = "One coded AVIF image holds at most " + Number(image::maximumAvifDimension) + " pixels per side.";
    if (output && format == ImageFormat::avif) return avif;
    return (format == ImageFormat::avif ? avif + " " : "") + "Images are limited to " + Number(registryImageDimension) + " pixels per side and " + Number(registryImagePixels) + " pixels in total.";
}
void ImageDecoder(Registry& target, std::string id, ImageFormat format, std::string notes) {
    target.addDecoder({std::move(id), std::string(kind::image), {},
        [format](Bytes source, const Options&, const Limits& limits) {
            // The registry's own image bounds (formats.hpp), and 16-bit PNG/TIFF rounded to
            // 8 bits and reported.
            image::DecodeOptions options;
            options.maximumSourceBytes = Least(limits.maximumSourceBytes, registryImageSourceBytes);
            options.maximumPixels = Least(limits.maximumModelBytes / 4, registryImagePixels);
            options.maximumDimension = registryImageDimension;
            options.resourceProfile = image::RasterProfile::photographic;
            options.allowPng16BitRenderingDerivative = true;
            auto decoded = image::DecodeImage(format, source, options);
            if (!decoded) {
                std::string message(image::ErrorMessage(decoded.issue.code));
                if (decoded.issue.code == image::DecodeError::invalid_dimensions) message += " " + ImageBound(format, false);
                return DecodeFailure(std::string(Code(decoded.issue.code)), std::move(message));
            }
            Decoded result;
            result.report = {{"width", Number(decoded.image.width)}, {"height", Number(decoded.image.height)},
                {"source_frames", Number(decoded.image.frameCount)},
                {"source_bits_per_channel", Number(decoded.image.sourceBitsPerChannel)}};
            // A HEIF container may hold several top-level images; only its primary one is decoded.
            if ((format == ImageFormat::heif || format == ImageFormat::avif) && decoded.image.frameCount > 1)
                result.report.push_back({"top_level_images", Number(decoded.image.frameCount)});
            result.model = MakeModel(kind::image, std::move(decoded.image));
            return result;
        }, std::move(notes)});
}
using ImageSettings = std::optional<Failure> (*)(const Options&, image::EncodeOptions&);
std::optional<Failure> OptionFailure(std::string message) { return Failure{"invalid_options", std::move(message)}; }
void ImageEncoder(Registry& target, std::string id, ImageFormat format, std::vector<OptionSpec> specs, ImageSettings settings,
                  std::string notes, bool lossy = false) {
    target.addEncoder({std::move(id), std::string(kind::image), std::move(specs),
        [format, settings](const Model& model, const Options& options, const Limits& limits) {
            const auto& source = ModelAs<image::Image>(model);
            image::EncodeOptions encode;
            encode.maximumOutputBytes = Least(limits.maximumOutputBytes, registryImageOutputBytes);
            encode.maximumPixels = registryImagePixels;
            encode.maximumDimension = registryImageDimension;
            encode.resourceProfile = image::RasterProfile::photographic;
            if (settings)
                if (auto failure = settings(options, encode)) return EncodeFailure(failure->code, failure->message);
            auto encoded = image::EncodeImage(format, source.width, source.height, source.rgba8, encode);
            if (!encoded) {
                std::string message(image::EncodeErrorMessage(encoded.error));
                if (encoded.error == image::EncodeError::invalid_dimensions) message += ". " + ImageBound(format, true);
                if (encoded.error == image::EncodeError::output_limit) message += " of " + Number(encode.maximumOutputBytes) + ".";
                return EncodeFailure(std::string(Code(encoded.error)), std::move(message));
            }
            Encoded result;
            result.bytes = std::move(encoded.bytes);
            if (format == ImageFormat::jpeg) result.report.push_back({"alpha_flattened", Flag(encoded.alphaFlattened)});
            if (format == ImageFormat::webp) result.report.push_back({"lossy_output", Flag(!encode.webpLossless)});
            if (format == ImageFormat::avif) result.report.push_back({"lossy_output", Flag(!encode.avifLossless)});
            return result;
        }, std::move(notes), lossy});
}
std::optional<Failure> JpegSettings(const Options& options, image::EncodeOptions& encode) {
    std::int64_t quality = encode.jpegQuality;
    if (!options.integer("jpeg_quality", 1, 100, quality)) return OptionFailure("jpeg_quality must be a whole number from 1 to 100.");
    encode.jpegQuality = static_cast<std::uint32_t>(quality);
    std::string alpha = "preserve";
    if (!options.choice("alpha_policy", {"preserve", "flatten_white"}, alpha)) return OptionFailure("alpha_policy must be preserve or flatten_white.");
    encode.alphaPolicy = alpha == "preserve" ? image::AlphaPolicy::preserve : image::AlphaPolicy::flatten_white;
    return std::nullopt;
}
std::optional<Failure> WebpSettings(const Options& options, image::EncodeOptions& encode) {
    if (!options.boolean("webp_lossless", encode.webpLossless)) return OptionFailure("webp_lossless must be true or false.");
    std::int64_t quality = encode.webpQuality;
    if (!options.integer("webp_quality", 1, 100, quality)) return OptionFailure("webp_quality must be a whole number from 1 to 100.");
    if (options.has("webp_quality") && encode.webpLossless) return OptionFailure("webp_quality requires webp_lossless=false.");
    encode.webpQuality = static_cast<std::uint32_t>(quality);
    return std::nullopt;
}
#if defined(ARKEN_IMAGE_HEIF_DECODER)
std::optional<Failure> AvifSettings(const Options& options, image::EncodeOptions& encode) {
    if (!options.boolean("avif_lossless", encode.avifLossless)) return OptionFailure("avif_lossless must be true or false.");
    std::int64_t quality = encode.avifQuality;
    if (!options.integer("avif_quality", 1, 100, quality)) return OptionFailure("avif_quality must be a whole number from 1 to 100.");
    if (options.has("avif_quality") && encode.avifLossless) return OptionFailure("avif_quality requires avif_lossless=false.");
    encode.avifQuality = static_cast<std::uint32_t>(quality);
    return std::nullopt;
}
#endif
std::optional<Failure> TiffSettings(const Options& options, image::EncodeOptions& encode) {
    if (!options.boolean("tiff_deflate", encode.tiffDeflate)) return OptionFailure("tiff_deflate must be true or false.");
    return std::nullopt;
}
void RegisterImages(Registry& target) {
    Format(target, "png", "PNG", "image", {"png"}, "image/png", sniff::Png);
    Format(target, "jpeg", "JPEG", "image", {"jpg", "jpeg", "jpe", "jfif"}, "image/jpeg", sniff::Jpeg);
    Format(target, "bmp", "Windows bitmap", "image", {"bmp", "dib"}, "image/bmp", sniff::Bmp);
    Format(target, "tga", "Truevision TGA", "image", {"tga"}, "image/x-tga", sniff::Tga);
    Format(target, "gif", "GIF", "image", {"gif"}, "image/gif", sniff::Gif);
    Format(target, "ico", "Windows icon", "image", {"ico"}, "image/vnd.microsoft.icon", sniff::Ico);
    Format(target, "cur", "Windows cursor", "image", {"cur"}, "image/x-win-bitmap", sniff::Cur);
    Format(target, "tiff", "TIFF", "image", {"tif", "tiff"}, "image/tiff", sniff::Tiff);
    Format(target, "webp", "WebP", "image", {"webp"}, "image/webp", sniff::Webp);
    Format(target, "dds", "DirectDraw Surface", "image", {"dds"}, "image/vnd-ms.dds", sniff::Dds);

    ImageDecoder(target, "png", ImageFormat::png, "sRGB, iCCP, cHRM and gAMA colour information is applied; 16-bit samples are rounded to 8 bits per channel.");
    ImageDecoder(target, "jpeg", ImageFormat::jpeg, "Exif orientation and an embedded ICC profile are applied; Adobe CMYK/YCCK is converted to RGB. Arithmetic-coded, lossless and 12-bit JPEG are rejected.");
    ImageDecoder(target, "bmp", ImageFormat::bmp, "OS/2 and Windows V1-V5 headers, 1-32 bit pixels, bitfields, RLE4/RLE8; linked colour profiles are rejected.");
    ImageDecoder(target, "tga", ImageFormat::tga, "Admitted transparency is preserved.");
    ImageDecoder(target, "gif", ImageFormat::gif, "The first frame only; source_frames reports how many the file holds.");
    ImageDecoder(target, "ico", ImageFormat::ico, "The largest rendition; source_frames reports how many the file holds. AND masks become transparency.");
    ImageDecoder(target, "cur", ImageFormat::ico, "The largest rendition; source_frames reports how many the file holds. The cursor hotspot is ignored.");
    ImageDecoder(target, "tiff", ImageFormat::tiff, "The first page; source_frames reports the page count. None, LZW, Deflate, PackBits, JPEG or CCITT (Modified Huffman, Group 3, Group 4) compression, and old-style JPEG when the file holds one complete JPEG stream; 16-bit samples are rounded to 8 bits. Floating-point and Lab TIFF are rejected.");
    ImageDecoder(target, "webp", ImageFormat::webp, "Lossy and lossless stills and the first frame of an animation; source_frames reports the frame count. An embedded ICC profile is applied.");
    ImageDecoder(target, "dds", ImageFormat::dds, "Supported DDS texture profiles only; others are rejected.");

    ImageEncoder(target, "png", ImageFormat::png, {}, nullptr, "Exact RGBA; no metadata is written.");
    ImageEncoder(target, "jpeg", ImageFormat::jpeg,
        {{"jpeg_quality", "integer:1..100", "95", "JPEG quality."},
         {"alpha_policy", "choice:preserve|flatten_white", "preserve", "Transparent images are rejected unless flatten_white composites them on white."}},
        JpegSettings, "Baseline JPEG; no metadata is written.", true);
    ImageEncoder(target, "bmp", ImageFormat::bmp, {}, nullptr, "Exact RGBA.");
    ImageEncoder(target, "tga", ImageFormat::tga, {}, nullptr, "Exact RGBA.");
    ImageEncoder(target, "ico", ImageFormat::ico, {}, nullptr, "One PNG-backed rendition of at most 256x256 pixels; larger images are rejected, never resized.");
    ImageEncoder(target, "tiff", ImageFormat::tiff,
        {{"tiff_deflate", "boolean", "false", "Deflate with a horizontal predictor instead of uncompressed strips."}}, TiffSettings, "One RGBA page.");
    ImageEncoder(target, "webp", ImageFormat::webp,
        {{"webp_lossless", "boolean", "true", "Exact RGBA; false writes lossy VP8 with exact alpha."},
         {"webp_quality", "integer:1..100", "90", "Lossy quality; requires webp_lossless=false."}},
        WebpSettings, "Lossless unless webp_lossless=false; lossy_output reports which. At most 16383 pixels per side. No metadata is written.");

#if defined(ARKEN_IMAGE_HEIF_DECODER)
    // Present only where the memory-only HEIC/AVIF codecs are compiled in.
    Format(target, "heic", "HEIC/HEIF image", "image", {"heic", "heif", "hif"}, "image/heic", sniff::Heic);
    Format(target, "avif", "AVIF", "image", {"avif"}, "image/avif", sniff::Avif);
    ImageDecoder(target, "heic", ImageFormat::heif, "The primary HEVC still image, 8 bits per channel, tiled or not; top_level_images reports a collection's image count when it holds more than one. Container rotation, mirroring and cropping, an RGB ICC profile and P3/BT.2020 primaries are applied; Exif is ignored. 10-bit, HDR (PQ, HLG) and premultiplied-alpha images and image sequences are rejected.");
    ImageDecoder(target, "avif", ImageFormat::avif, "The primary AV1 still image, 8 bits per channel; otherwise as for heic. One coded image or tile holds at most 8192 pixels per side. Animated AVIF is rejected.");
    ImageEncoder(target, "avif", ImageFormat::avif,
        {{"avif_lossless", "boolean", "true", "Exact RGBA; false writes lossy 4:2:0 colour with exact alpha."},
         {"avif_quality", "integer:1..100", "60", "Lossy quality; requires avif_lossless=false."}},
        AvifSettings, "Lossless unless avif_lossless=false; lossy_output reports which. At most 8192 pixels per side; encoding 12 megapixels takes about 25 seconds. No metadata is written.");
#endif
}

// ---- Audio ----
using Container = audio::Container;
std::string_view Code(audio::Error error) noexcept {
    using E = audio::Error;
    switch (error) {
    case E::none: return "none";
    case E::input_too_large: return "source_limit";
    case E::truncated: return "truncated";
    case E::wrong_magic: return "wrong_magic";
    case E::unsupported_container: return "unsupported_container";
    case E::unsupported_encoding: return "unsupported_encoding";
    case E::unsupported_float: return "unsupported_float";
    case E::unsupported_bit_depth: return "unsupported_bit_depth";
    case E::invalid_header: return "invalid_header";
    case E::invalid_layout: return "invalid_layout";
    case E::invalid_sample_padding: return "invalid_sample_padding";
    case E::channel_limit: return "channel_limit";
    case E::sample_rate_limit: return "sample_rate_limit";
    case E::sample_limit: return "sample_limit";
    case E::metadata_limit: return "metadata_limit";
    case E::output_limit: return "output_limit";
    case E::invalid_metadata: return "invalid_metadata";
    case E::corrupt_stream: return "corrupt_stream";
    case E::checksum_mismatch: return "checksum_mismatch";
    case E::length_mismatch: return "length_mismatch";
    case E::invalid_audio: return "invalid_audio";
    case E::allocation_failed: return "allocation_failed";
    case E::codec_failed: return "codec_failed";
    case E::verify_failed: return "verify_failed";
    case E::unsupported_sample_rate: return "unsupported_sample_rate";
    case E::chained_stream: return "chained_stream";
    case E::unsupported_channel_mapping: return "unsupported_channel_mapping";
    case E::resampling_required: return "resampling_required";
    case E::invalid_option: return "invalid_options";
    case E::bitrate_too_low_for_gapless_tag: return "bitrate_too_low_for_gapless_tag";
    }
    return "audio_failed";
}
audio::Limits AudioLimits(const Limits& limits) {
    auto bounded = StandaloneAudioLimits();
    bounded.maximumSourceBytes = Least(bounded.maximumSourceBytes, limits.maximumSourceBytes);
    bounded.maximumOutputBytes = Least(bounded.maximumOutputBytes, limits.maximumOutputBytes);
    bounded.maximumTotalSamples = Least(bounded.maximumTotalSamples, limits.maximumModelBytes / 4);
    return bounded;
}
using AudioDecode = audio::DecodeResult (*)(Bytes, const audio::Limits&) noexcept;
void AudioDecoder(Registry& target, std::string id, AudioDecode decode, std::string notes) {
    target.addDecoder({std::move(id), std::string(kind::audio), {},
        [decode](Bytes source, const Options&, const Limits& limits) {
            auto decoded = decode(source, AudioLimits(limits));
            if (!decoded) return DecodeFailure(std::string(Code(decoded.issue.code)), std::string(audio::ErrorMessage(decoded.issue.code)));
            const auto& pcm = decoded.audio;
            const auto& r = decoded.report;
            Decoded result;
            result.report = {{"sample_rate", Number(pcm.sampleRate)}, {"channels", Number(pcm.channels)},
                {"bits_per_sample", Number(pcm.bitsPerSample)}, {"frames", Number(pcm.frames)},
                {"skipped_metadata", Number(std::uint64_t{r.skippedChunks} + r.ignoredMetadataBlocks + r.skippedTags)},
                {"comments_dropped", Flag(r.ignoredComments || r.droppedComments > 0)}, {"lossy_source", Flag(r.lossy)}};
            if (r.lossy) {
                const Report lossy{{"encoder_delay_trimmed", Flag(r.encoderDelayTrimmed)}, {"encoder_delay_unknown", Flag(r.encoderDelayUnknown)},
                    {"trimmed_leading_frames", Number(r.trimmedLeadingFrames)}, {"trimmed_trailing_frames", Number(r.trimmedTrailingFrames)},
                    {"comments_dropped_count", Number(r.droppedComments)}, {"tags_skipped", Number(r.skippedTags)},
                    {"streams_skipped", Number(r.skippedStreams)}, {"original_sample_rate", Number(r.originalSampleRate)},
                    {"silenced_frames", Number(r.silencedFrames)}};
                result.report.insert(result.report.end(), lossy.begin(), lossy.end());
            }
            result.model = MakeModel(kind::audio, std::move(decoded.audio));
            return result;
        }, std::move(notes)});
}
// Reads the controls the encoder declared; the ones it did not declare never reach it.
std::optional<Failure> LossySettings(const Options& options, audio::LossyOptions& out) {
    std::int64_t value = out.vorbisQuality;
    if (!options.integer("vorbis_quality", 0, 100, value)) return OptionFailure("vorbis_quality must be a whole number from 0 to 100.");
    out.vorbisQuality = static_cast<std::uint32_t>(value);
    value = out.opusBitrateKbps;
    if (!options.integer("opus_bitrate_kbps", 6, 510, value)) return OptionFailure("opus_bitrate_kbps must be a whole number from 6 to 510.");
    out.opusBitrateKbps = static_cast<std::uint32_t>(value);
    std::string control = "cbr";
    if (!options.choice("mp3_rate_control", {"cbr", "vbr"}, control)) return OptionFailure("mp3_rate_control must be cbr or vbr.");
    const bool vbr = control == "vbr";
    out.mp3RateControl = vbr ? audio::Mp3RateControl::vbr : audio::Mp3RateControl::cbr;
    value = out.mp3BitrateKbps;
    if (!options.integer("mp3_bitrate_kbps", 8, 320, value)) return OptionFailure("mp3_bitrate_kbps must be a whole number from 8 to 320.");
    if (options.has("mp3_bitrate_kbps") && vbr) return OptionFailure("mp3_bitrate_kbps requires mp3_rate_control=cbr.");
    out.mp3BitrateKbps = static_cast<std::uint32_t>(value);
    value = out.mp3VbrQuality;
    if (!options.integer("mp3_vbr_quality", 0, 9, value)) return OptionFailure("mp3_vbr_quality must be a whole number from 0 to 9.");
    if (options.has("mp3_vbr_quality") && !vbr) return OptionFailure("mp3_vbr_quality requires mp3_rate_control=vbr.");
    out.mp3VbrQuality = static_cast<std::uint32_t>(value);
    return std::nullopt;
}
void AudioEncoder(Registry& target, std::string id, Container container, std::vector<OptionSpec> specs, std::string notes) {
    target.addEncoder({std::move(id), std::string(kind::audio), std::move(specs),
        [container](const Model& model, const Options& options, const Limits& limits) {
            const auto& pcm = ModelAs<audio::Audio>(model);
            audio::LossyOptions lossy;
            if (audio::IsLossy(container))
                if (auto failure = LossySettings(options, lossy)) return EncodeFailure(failure->code, failure->message);
            const auto bounded = AudioLimits(limits);
            audio::EncodeResult encoded;
            switch (container) {
            case Container::wav: encoded = audio::EncodeWav(pcm, bounded); break;
            case Container::flac: encoded = audio::EncodeFlac(pcm, bounded); break;
            case Container::aiff: encoded = audio::EncodeAiff(pcm, bounded); break;
            case Container::vorbis: encoded = audio::EncodeVorbis(pcm, lossy, bounded); break;
            case Container::opus: encoded = audio::EncodeOpus(pcm, lossy, bounded); break;
            case Container::mp3: encoded = audio::EncodeMp3(pcm, lossy, bounded); break;
            }
            if (!encoded) {
                std::string message(audio::ErrorMessage(encoded.error));
                if (encoded.error == audio::Error::bitrate_too_low_for_gapless_tag)
                    message += " This source needs mp3_bitrate_kbps of at least " + Number(audio::Mp3MinimumCbrBitrateKbps(pcm.sampleRate, pcm.channels))
                        + " or mp3_rate_control=vbr.";
                return EncodeFailure(std::string(Code(encoded.error)), std::move(message));
            }
            Encoded result;
            result.bytes = std::move(encoded.bytes);
            result.report = {{"lossy_output", Flag(audio::IsLossy(container))},
                {"channel_mask_dropped", Flag(container == Container::aiff && pcm.channelMask.has_value())}};
            return result;
        }, std::move(notes), audio::IsLossy(container)});
}
void RegisterAudio(Registry& target) {
    Format(target, "wav", "WAV", "audio", {"wav"}, "audio/wav", sniff::Wav);
    Format(target, "flac", "FLAC", "audio", {"flac"}, "audio/flac", sniff::Flac);
    Format(target, "aiff", "AIFF", "audio", {"aiff", "aif", "aifc"}, "audio/aiff", sniff::Aiff);
    Format(target, "mp3", "MP3", "audio", {"mp3"}, "audio/mpeg", sniff::Mp3);
    Format(target, "opus", "Opus in Ogg", "audio", {"opus"}, "audio/ogg; codecs=opus", sniff::Opus);
    Format(target, "vorbis", "Vorbis in Ogg", "audio", {"ogg", "oga"}, "audio/ogg; codecs=vorbis", sniff::Vorbis);

    AudioDecoder(target, "wav", audio::DecodeWav, "Integer PCM, 4-32 bit. Float, A-law, mu-law, ADPCM, RF64 and Wave64 are rejected. Extra chunks are counted in skipped_metadata.");
    AudioDecoder(target, "flac", audio::DecodeFlac, "Native FLAC; frame CRCs and the stream MD5 are checked. Ogg FLAC is rejected. Tags and pictures are not carried.");
    AudioDecoder(target, "aiff", audio::DecodeAiff, "AIFF and AIFF-C with NONE, twos, sowt or raw integer PCM. Float and compressed AIFF-C are rejected.");
    AudioDecoder(target, "mp3", audio::DecodeMp3, "MPEG-1, 2 and 2.5 Layer III to 16-bit PCM. Delay and padding are trimmed only with a LAME or Lavc gapless tag, else encoder_delay_unknown is true. Tags are not carried.");
    AudioDecoder(target, "opus", audio::DecodeOpus, "Mapping families 0 and 1, decoded at 48 kHz to 16-bit PCM; original_sample_rate reports the declared input rate. Chained streams are rejected.");
    AudioDecoder(target, "vorbis", audio::DecodeVorbis, "Decoded to 16-bit PCM at the stream's rate. Chained streams and Ogg files without a Vorbis stream are rejected.");

    AudioEncoder(target, "wav", Container::wav, {}, "Exact integer samples, rate, channel order and channel mask.");
    AudioEncoder(target, "flac", Container::flac, {}, "Exact integer samples, rate, channel order and channel mask; level 5, verified while encoding.");
    AudioEncoder(target, "aiff", Container::aiff, {}, "Exact integer samples and channel order; AIFF has no channel mask (channel_mask_dropped).");
    const std::string generation = " lossy_source and lossy_output together mean a second generation of coding loss.";
    AudioEncoder(target, "mp3", Container::mp3,
        {{"mp3_rate_control", "choice:cbr|vbr", "cbr", "Constant bitrate, or variable bitrate at mp3_vbr_quality."},
         {"mp3_bitrate_kbps", "integer:8..320", "192", "A legal Layer III bitrate for the sample rate; requires cbr."},
         {"mp3_vbr_quality", "integer:0..9", "2", "0 is best, 9 is smallest; requires vbr."}},
        "1-2 channels at a standard MP3 rate (8-48 kHz); never resampled or downmixed." + generation);
    AudioEncoder(target, "opus", Container::opus,
        {{"opus_bitrate_kbps", "integer:6..510", "128", "Target bitrate, unconstrained VBR."}},
        "1-2 channels at 8, 12, 16, 24 or 48 kHz; never resampled or downmixed." + generation);
    AudioEncoder(target, "vorbis", Container::vorbis,
        {{"vorbis_quality", "integer:0..100", "50", "libvorbis VBR quality from -0.1 to 1.0."}},
        "1-2 channels at the source rate; never downmixed." + generation);
}

// ---- Documents ----
void AppendBlocks(const document::Document& model, Report& report) {
    DocumentResult counts;
    CountDocumentBlocks(model, counts);
    const Report blocks{{"paragraphs", Number(counts.paragraphs)}, {"headings", Number(counts.headings)}, {"list_items", Number(counts.listItems)},
        {"tables", Number(counts.tables)}, {"table_rows", Number(counts.tableRows)}, {"block_quotes", Number(counts.blockQuotes)},
        {"code_blocks", Number(counts.codeBlocks)}, {"thematic_breaks", Number(counts.thematicBreaks)}};
    report.insert(report.end(), blocks.begin(), blocks.end());
}
using DocumentExtract = document::ExtractResult (*)(Bytes, const document::ExtractOptions&) noexcept;
void DocumentDecoder(Registry& target, std::string id, DocumentExtract extract, std::string notes) {
    target.addDecoder({std::move(id), std::string(kind::document), {},
        [extract](Bytes source, const Options&, const Limits& limits) {
            auto settings = StandaloneDocumentOptions().extract;
            settings.maximumSourceBytes = Least(settings.maximumSourceBytes, limits.maximumSourceBytes);
            settings.maximumBlocks = Least(settings.maximumBlocks, limits.maximumItems);
            auto extracted = extract(source, settings);
            if (!extracted) return DecodeFailure(std::string(document::ErrorCode(extracted.error)), std::string(document::ErrorMessage(extracted.error)));
            Decoded result;
            AppendBlocks(extracted.document, result.report);
            result.model = MakeModel(kind::document, std::move(extracted.document));
            return result;
        }, std::move(notes)});
}
void TextDocumentDecoder(Registry& target, std::string id, document::TextDocumentFormat format, bool notesOption, std::string notes) {
    std::vector<OptionSpec> specs;
    if (notesOption) specs.push_back({"include_notes", "boolean", "false", "Append each slide's speaker notes as a trailing Notes: paragraph."});
    target.addDecoder({std::move(id), std::string(kind::document), std::move(specs),
        [format](Bytes source, const Options& options, const Limits& limits) {
            bool includeNotes = false;
            if (!options.boolean("include_notes", includeNotes)) return Misuse("include_notes must be true or false.");
            auto settings = StandaloneTextDocumentOptions(includeNotes);
            settings.extract.maximumSourceBytes = Least(settings.extract.maximumSourceBytes, limits.maximumSourceBytes);
            settings.extract.maximumBlocks = Least(settings.extract.maximumBlocks, limits.maximumItems);
            auto extracted = document::ExtractTextDocument(format, source, settings);
            if (!extracted) return DecodeFailure(std::string(document::ErrorCode(extracted.error)), std::string(document::ErrorMessage(extracted.error)));
            Decoded result;
            AppendBlocks(extracted.document, result.report);
            const auto& r = extracted.report;
            const auto& x = r.excluded;
            const Report more{{"slides", Number(r.slides)}, {"chapters", Number(r.chapters)}, {"notes_included", Number(r.notesIncluded)},
                {"toc_headings", Number(r.tocHeadings)}, {"excluded_images", Number(x.images)}, {"excluded_graphics", Number(x.graphics)},
                {"excluded_notes", Number(x.notes)}, {"excluded_annotations", Number(x.annotations)}, {"excluded_deletions", Number(x.deletions)},
                {"excluded_placeholders", Number(x.placeholders)}, {"excluded_scripts", Number(x.scripts)},
                {"excluded_navigation", Number(x.navigation)}, {"excluded_non_linear", Number(x.nonLinear)},
                {"excluded_unsupported_items", Number(x.unsupportedItems)}};
            result.report.insert(result.report.end(), more.begin(), more.end());
            result.model = MakeModel(kind::document, std::move(extracted.document));
            return result;
        }, std::move(notes)});
}
using DocumentSerialize = document::TextResult (*)(const document::Document&, const document::SerializeOptions&) noexcept;
void DocumentEncoder(Registry& target, std::string id, DocumentSerialize serialize, std::string notes) {
    target.addEncoder({std::move(id), std::string(kind::document), {},
        [serialize](const Model& model, const Options&, const Limits& limits) {
            auto settings = StandaloneDocumentOptions().serialize;
            settings.maximumOutputBytes = Least(settings.maximumOutputBytes, limits.maximumOutputBytes);
            const auto text = serialize(ModelAs<document::Document>(model), settings);
            if (!text) return EncodeFailure(std::string(document::ErrorCode(text.error)), std::string(document::ErrorMessage(text.error)));
            Encoded result;
            result.bytes = Raw(text.text);
            return result;
        }, std::move(notes), true});
}
void RegisterDocuments(Registry& target) {
    Format(target, "docx", "Word document", "document", {"docx"}, "application/vnd.openxmlformats-officedocument.wordprocessingml.document", sniff::Docx);
    Format(target, "rtf", "Rich Text Format", "document", {"rtf"}, "application/rtf", sniff::Rtf);
    Format(target, "pptx", "PowerPoint presentation", "document", {"pptx"}, "application/vnd.openxmlformats-officedocument.presentationml.presentation", sniff::Pptx);
    Format(target, "odt", "OpenDocument text", "document", {"odt"}, "application/vnd.oasis.opendocument.text", sniff::Odt);
    Format(target, "odp", "OpenDocument presentation", "document", {"odp"}, "application/vnd.oasis.opendocument.presentation", sniff::Odp);
    Format(target, "epub", "EPUB", "ebook", {"epub"}, "application/epub+zip", sniff::Epub);
    Format(target, "txt", "Plain text", "document", {"txt", "text"}, document::MediaType(document::OutputFormat::text));

    DocumentDecoder(target, "docx", document::ExtractDocx, "The main story: headings, paragraphs, lists, tables and links. Headers, footers, notes, comments, text boxes and images are excluded; encrypted and macro-enabled files are rejected.");
    DocumentDecoder(target, "rtf", document::ExtractRtf, "Unicode escapes and code pages 1250-1254 and 1257; text in other code pages is rejected. Headers, footers, footnotes, pictures and objects are dropped.");
    using TF = document::TextDocumentFormat;
    TextDocumentDecoder(target, "pptx", TF::pptx, true, "Slide text in presentation order. Excluded content is counted; encrypted and macro-enabled files are rejected.");
    TextDocumentDecoder(target, "odt", TF::odt, false, "The body. Footnotes, comments, headers, footers, frames and images are excluded (counted); password-protected files are rejected.");
    TextDocumentDecoder(target, "odp", TF::odp, true, "Page text in order. Excluded content is counted; password-protected files are rejected.");
    TextDocumentDecoder(target, "epub", TF::epub, false, "The well-formed XHTML spine of EPUB 2 or 3. Excluded content is counted; DRM-protected books are rejected.");
    DocumentEncoder(target, "txt", document::SerializeText, "UTF-8 with LF line ends; tab-separated table rows; link URLs in parentheses.");
    DocumentEncoder(target, "markdown", document::SerializeMarkdown, "Escaped CommonMark with GFM tables; links only for http, https and mailto; never raw HTML.");
}

// ---- Tables ----
using tabular::TableFormat;
std::optional<Failure> Delimiter(const Options& options, char& out) {
    std::string name = "comma";
    if (!options.choice("delimiter", {"comma", "semicolon", "tab"}, name)) return OptionFailure("delimiter must be comma, semicolon or tab.");
    out = name == "comma" ? ',' : name == "semicolon" ? ';' : '\t';
    return std::nullopt;
}
void TableDecoder(Registry& target, std::string id, TableFormat format, std::vector<OptionSpec> specs, std::string notes) {
    target.addDecoder({std::move(id), std::string(kind::table), std::move(specs),
        [format](Bytes source, const Options& options, const Limits& limits) {
            TableOptions table;
            table.input = format;
            if (format == TableFormat::csv)
                if (auto failure = Delimiter(options, table.delimiter)) return DecodeFailure(failure->code, failure->message);
            const bool workbook = format == TableFormat::xlsx || format == TableFormat::ods;
            if (workbook && options.has("sheet_index") && options.has("sheet_name"))
                return Misuse("sheet_index and sheet_name are exclusive.");
            std::int64_t index = 0;
            if (workbook && options.has("sheet_index")) {
                if (!options.integer("sheet_index", 0, std::numeric_limits<std::uint32_t>::max(), index))
                    return Misuse("sheet_index must be a zero-based whole number.");
                table.sheet = {tabular::SheetSelection::index, static_cast<std::uint32_t>(index), {}};
            }
            if (const auto name = options.text("sheet_name"); workbook && name) {
                if (name->empty() || name->size() > 1024) return Misuse("sheet_name must hold 1 to 1024 bytes.");
                table.sheet = {tabular::SheetSelection::name, 0, std::string(*name)};
            }
            auto settings = StandaloneTableOptions(table).read;
            settings.maximumSourceBytes = Least(settings.maximumSourceBytes, limits.maximumSourceBytes);
            settings.table.maximumCells = Least(settings.table.maximumCells, limits.maximumItems);
            auto read = tabular::ReadTable(format, source, settings);
            if (!read) return DecodeFailure(std::string(tabular::ErrorCode(read.error)), std::string(tabular::ErrorMessage(read.error)));
            const auto& r = read.report;
            if (r.sheets.size() > maximumTableSheets) return DecodeFailure("sheet_limit", "The workbook holds more than 4096 sheets.");
            Decoded result;
            result.report = {{"rows", Number(r.rows)}, {"columns", Number(r.columns)}, {"ragged_rows", Number(r.raggedRows)}};
            if (workbook) {
                const Report more{{"sheet_count", Number(r.sheets.size())}, {"selected_sheet", Number(r.selectedSheet)},
                    {"merged_ranges", Number(r.mergedRanges.size())}, {"formulas", Number(r.formulas)},
                    {"formulas_without_value", Number(r.formulasWithoutValue)}, {"trimmed_repeated_rows", Number(r.trimmedRepeatedRows)},
                    {"trimmed_repeated_cells", Number(r.trimmedRepeatedCells)}};
                result.report.insert(result.report.end(), more.begin(), more.end());
                // One entry per sheet; sheet_count is complete when this list is cut.
                for (std::size_t i = 0; i < r.sheets.size() && i < 64; ++i) result.report.push_back({"sheet_names", r.sheets[i].name});
            } else {
                result.report.push_back({"byte_order_mark", Flag(r.byteOrderMark)});
            }
            result.model = MakeModel(kind::table, std::move(read.table));
            return result;
        }, std::move(notes)});
}
void TableEncoder(Registry& target, std::string id, TableFormat format, std::vector<OptionSpec> specs, std::string notes) {
    target.addEncoder({std::move(id), std::string(kind::table), std::move(specs),
        [format](const Model& model, const Options& options, const Limits& limits) {
            TableOptions table;
            table.output = format;
            if (format == TableFormat::csv)
                if (auto failure = Delimiter(options, table.delimiter)) return EncodeFailure(failure->code, failure->message);
            if (format == TableFormat::json) {
                std::string shape = "arrays";
                if (!options.choice("json_shape", {"arrays", "objects"}, shape)) return Rejected("json_shape must be arrays or objects.");
                table.json = shape == "objects" ? tabular::JsonShape::objects : tabular::JsonShape::arrays;
            }
            auto settings = StandaloneTableOptions(table).write;
            settings.maximumOutputBytes = Least(settings.maximumOutputBytes, limits.maximumOutputBytes);
            const auto written = tabular::WriteTable(format, ModelAs<tabular::Table>(model), settings);
            if (!written) return EncodeFailure(std::string(tabular::ErrorCode(written.error)), std::string(tabular::ErrorMessage(written.error)));
            Encoded result;
            result.bytes = Raw(written.text);
            if (format == TableFormat::json) result.report.push_back({"renamed_keys", Number(written.renamedKeys)});
            return result;
        }, std::move(notes), true});
}
void RegisterTables(Registry& target) {
    Format(target, "csv", "CSV", "table", {"csv"}, tabular::MediaType(TableFormat::csv));
    Format(target, "tsv", "TSV", "table", {"tsv", "tab"}, "text/tab-separated-values; charset=utf-8");
    Format(target, "json", "JSON", "data", {"json"}, tabular::MediaType(TableFormat::json));
    Format(target, "xlsx", "Excel workbook", "table", {"xlsx"}, "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", sniff::Xlsx);
    Format(target, "ods", "OpenDocument spreadsheet", "table", {"ods"}, "application/vnd.oasis.opendocument.spreadsheet", sniff::Ods);

    const std::vector<OptionSpec> delimiter{{"delimiter", "choice:comma|semicolon|tab", "comma", "CSV field delimiter."}};
    const std::vector<OptionSpec> sheet{{"sheet_index", "integer:0..4294967295", "", "Zero-based sheet, hidden sheets included; the first visible sheet when absent."},
        {"sheet_name", "text", "", "Exact sheet name; exclusive with sheet_index."}};
    const std::string cached = " Cached values only: formulas are never evaluated. Dates become ISO 8601; merged ranges are counted, not expanded; formatting is not carried.";
    TableDecoder(target, "csv", TableFormat::csv, delimiter, "UTF-8, RFC 4180. JSON-grammar numbers and true/false become typed cells; short rows are padded (ragged_rows).");
    TableDecoder(target, "tsv", TableFormat::tsv, {}, "UTF-8, tab-separated with RFC 4180 quoting; short rows are padded (ragged_rows).");
    TableDecoder(target, "json", TableFormat::json, {}, "An array of scalar arrays or of flat objects; any other JSON is rejected as not a table.");
    TableDecoder(target, "xlsx", TableFormat::xlsx, sheet, "One worksheet." + cached + " Encrypted, macro-enabled, XLSB and XLS files are rejected.");
    TableDecoder(target, "ods", TableFormat::ods, sheet, "One sheet." + cached + " Encrypted and flat files are rejected.");
    TableEncoder(target, "csv", TableFormat::csv, delimiter, "UTF-8, RFC 4180 quoting, LF line ends. Cell types and display text are not written.");
    TableEncoder(target, "tsv", TableFormat::tsv, {}, "UTF-8, RFC 4180 quoting with tabs, LF line ends. Cell types and display text are not written.");
    TableEncoder(target, "json", TableFormat::json, {{"json_shape", "choice:arrays|objects", "arrays", "Row arrays, or one object per row keyed by the first row."}},
        "Numbers only when they round-trip exactly; dates and errors become strings. renamed_keys counts empty or duplicate object keys.");
}

// ---- Markup and subtitles ----
void MarkupTranscoder(Registry& target, std::string from, std::string to, markup::Format input, markup::Format output,
                      std::vector<OptionSpec> specs, std::string notes) {
    target.addTranscoder({std::move(from), std::move(to), std::move(specs),
        [input, output](Bytes source, const Options& options, const Limits&) {
            MarkupOptions settings;
            settings.input = input;
            settings.output = output;
            if (!options.boolean("drop_navigation", settings.dropNavigation)) return Rejected("drop_navigation must be true or false.");
            if (!options.boolean("full_document", settings.fullDocument)) return Rejected("full_document must be true or false.");
            auto converted = ConvertStandaloneMarkup(settings, source);
            if (!converted) {
                if (converted.markupError == markup::Error::none)
                    return EncodeFailure(converted.error == Error::input_limit ? "source_limit" : "conversion_failed", std::string(MarkupErrorMessage(converted.error)));
                std::string message(markup::ErrorMessage(converted.markupError));
                if (converted.line) message += " (line " + Number(converted.line) + ")";
                return EncodeFailure(std::string(markup::ErrorCode(converted.markupError)), std::move(message));
            }
            Encoded result;
            result.bytes = std::move(converted.bytes);
            const auto& h = converted.html;
            const auto& m = converted.markdown;
            const auto& s = converted.subtitles;
            if (input == markup::Format::html)
                result.report = {{"dropped_elements", Number(h.scriptStyleDropped + h.embeddedDropped + h.hiddenDropped + h.navigationDropped)},
                    {"links_as_text", Number(h.linksAsText)}, {"images_as_text", Number(h.imagesAsText)}, {"images_dropped", Number(h.imagesDropped)},
                    {"tables_as_paragraphs", Number(h.tablesAsParagraphs)}, {"comments_skipped", Number(h.commentsSkipped)},
                    {"unknown_entities", Number(h.unknownEntities)}};
            else if (input == markup::Format::markdown)
                result.report = {{"links", Number(m.links)}, {"images", Number(m.images)}, {"unsafe_links", Number(m.unsafeLinks)},
                    {"unsafe_images", Number(m.unsafeImages)}, {"html_escaped", Number(m.htmlEscaped)}, {"unknown_entities", Number(m.unknownEntities)}};
            else
                result.report = {{"cues", Number(s.cues)}, {"missing_indices", Number(s.missingIndices)},
                    {"dropped_identifiers", Number(s.identifiersDropped)}, {"dropped_cue_settings", Number(s.settingsDropped)},
                    {"dropped_blocks", Number(s.headerLinesDropped + s.notesDropped + s.styleBlocksDropped + s.regionBlocksDropped)},
                    {"stripped_tags", Number(s.tagsStripped + s.overridesStripped)}};
            return result;
        }, std::move(notes), true});
}
void RegisterMarkup(Registry& target) {
    using M = markup::Format;
    Format(target, "html", "HTML", "markup", {"html", "htm"}, markup::MediaType(M::html), sniff::Html);
    Format(target, "markdown", "Markdown", "markup", {"md", "markdown"}, markup::MediaType(M::markdown));
    Format(target, "srt", "SubRip subtitles", "subtitle", {"srt"}, markup::MediaType(M::srt), sniff::Srt);
    Format(target, "vtt", "WebVTT subtitles", "subtitle", {"vtt"}, markup::MediaType(M::vtt), sniff::Vtt);

    MarkupTranscoder(target, "html", "markdown", M::html, M::markdown,
        {{"drop_navigation", "boolean", "false", "Also drop nav, aside, header and footer."}},
        "UTF-8 HTML. Scripts, styles, embedded and hidden content are dropped; only http, https and mailto links are kept. Each drop is counted.");
    MarkupTranscoder(target, "markdown", "html", M::markdown, M::html,
        {{"full_document", "boolean", "false", "A complete HTML document titled by the first heading instead of a fragment."}},
        "A CommonMark subset with GFM tables. Raw HTML is escaped; unsafe link schemes become text.");
    MarkupTranscoder(target, "srt", "vtt", M::srt, M::vtt, {}, "Keeps cue times, text and b/i/u; coordinates, font tags and override codes are dropped and counted.");
    MarkupTranscoder(target, "vtt", "srt", M::vtt, M::srt, {}, "Keeps cue times, text and b/i/u; settings, identifiers, notes, styles and regions are dropped and counted.");
}
} // namespace

std::span<const FamilyLimitsRow> FamilyLimitsTable() noexcept { return familyLimits; }
const Limits& FamilyLimits(std::string_view family) noexcept {
    for (const auto& row : familyLimits)
        if (row.family == family) return row.limits;
    return familyLimits.back().limits;
}
std::uint64_t MaximumFamilySourceBytes() noexcept {
    std::uint64_t largest = 0;
    for (const auto& row : familyLimits) largest = std::max(largest, row.limits.maximumSourceBytes);
    return largest;
}
void RegisterBuiltInFormats(Registry& target) {
    RegisterImages(target);
    RegisterAudio(target);
    RegisterDocuments(target);
    RegisterTables(target);
    RegisterMarkup(target);
    for (auto& sample : BuiltInSamples()) target.addSample(std::move(sample));
}

namespace {
void Validate(Assembly& a) {
    const auto& r = a.registry;
    const auto quoted = [](std::string_view id) { return "'" + std::string(id) + "'"; };
    const auto fail = [&](const std::string& owner, const std::string& message) { a.errors.push_back(owner + ": " + message); };
    const auto known = [&](const std::string& owner, const std::string& step, std::string_view id) {
        if (!r.format(id)) fail(owner, step + " names the unregistered format " + quoted(id) + ".");
    };
    const auto step = [&](const std::string& owner, const std::string& name, bool callable, const std::vector<OptionSpec>& options) {
        if (!callable) fail(owner, name + " has no function.");
        for (const auto& option : options)
            if (option.name.empty() || option.type.empty()) fail(owner, name + " declares an option without a name or type.");
    };
    const auto lower = [](std::string_view text) {
        return std::none_of(text.begin(), text.end(), [](char c) { return c >= 'A' && c <= 'Z'; });
    };
    for (std::size_t i = 0; i < r.formats().size(); ++i) {
        const auto& f = r.formats()[i];
        const auto& owner = a.formatOwners[i];
        const auto name = "format " + quoted(f.id);
        if (f.id.empty() || !lower(f.id)) fail(owner, name + " needs a nonempty lowercase id.");
        for (std::size_t j = 0; j < i; ++j)
            if (r.formats()[j].id == f.id) {
                fail(owner, name + " is already registered by " + a.formatOwners[j] + "; register only a Decoder or Encoder for it.");
                break;
            }
        if (f.name.empty() || f.family.empty()) fail(owner, name + " needs a display name and a family.");
        if (f.mediaType.empty()) fail(owner, name + " has an empty media type.");
        if (f.extensions.empty()) fail(owner, name + " has no file extension.");
        for (const auto& extension : f.extensions)
            if (extension.empty() || extension.front() == '.' || !lower(extension))
                fail(owner, name + " has the invalid extension " + quoted(extension) + " (expected lowercase text without a leading dot).");
    }
    for (std::size_t i = 0; i < r.decoders().size(); ++i) {
        const auto& d = r.decoders()[i];
        const auto name = "decoder " + quoted(d.format);
        known(a.decoderOwners[i], name, d.format);
        if (d.model.empty()) fail(a.decoderOwners[i], name + " has no model kind.");
        step(a.decoderOwners[i], name, bool(d.run), d.options);
    }
    for (std::size_t i = 0; i < r.encoders().size(); ++i) {
        const auto& e = r.encoders()[i];
        const auto name = "encoder " + quoted(e.format);
        known(a.encoderOwners[i], name, e.format);
        if (e.model.empty()) fail(a.encoderOwners[i], name + " has no model kind.");
        step(a.encoderOwners[i], name, bool(e.run), e.options);
    }
    for (std::size_t i = 0; i < r.transforms().size(); ++i) {
        const auto& t = r.transforms()[i];
        const auto name = "transform " + quoted(t.from) + " to " + quoted(t.to);
        if (t.from.empty() || t.to.empty()) fail(a.transformOwners[i], name + " needs two model kinds.");
        step(a.transformOwners[i], name, bool(t.run), t.options);
    }
    for (std::size_t i = 0; i < r.transcoders().size(); ++i) {
        const auto& t = r.transcoders()[i];
        const auto name = "transcoder " + quoted(t.from) + " to " + quoted(t.to);
        known(a.transcoderOwners[i], name, t.from);
        known(a.transcoderOwners[i], name, t.to);
        step(a.transcoderOwners[i], name, bool(t.run), t.options);
    }
    for (std::size_t i = 0; i < r.filters().size(); ++i) {
        const auto& f = r.filters()[i];
        const auto name = "filter on " + quoted(f.model);
        if (f.model.empty()) fail(a.filterOwners[i], name + " has no model kind.");
        if (f.options.empty()) fail(a.filterOwners[i], name + " declares no option, so nothing can select it.");
        step(a.filterOwners[i], name, bool(f.run), f.options);
    }
    for (std::size_t i = 0; i < r.samples().size(); ++i) {
        const auto& s = r.samples()[i];
        const auto name = "sample " + quoted(s.name);
        known(a.sampleOwners[i], name, s.format);
        if (s.bytes.empty()) fail(a.sampleOwners[i], name + " is empty.");
    }
}
}
std::string Assembly::errorText() const {
    std::string text = "The format registry is invalid:";
    for (const auto& error : errors) text += "\n- " + error;
    return text;
}
Assembly Assemble(std::span<const Contribution> capsules) {
    Assembly a;
    const auto total = [&] {
        const auto& r = a.registry;
        return r.formats().size() + r.decoders().size() + r.encoders().size() + r.transforms().size() + r.transcoders().size() + r.filters().size();
    };
    const auto contribute = [&](const Contribution& contribution) {
        const std::string owner(contribution.owner);
        const auto before = total();
        try {
            contribution.add(a.registry);
        } catch (const std::exception& e) {
            a.errors.push_back(owner + ": registration failed: " + e.what());
        } catch (...) {
            a.errors.push_back(owner + ": registration failed.");
        }
        if (total() == before) a.errors.push_back(owner + ": registers nothing.");
        a.formatOwners.resize(a.registry.formats().size(), owner);
        a.decoderOwners.resize(a.registry.decoders().size(), owner);
        a.encoderOwners.resize(a.registry.encoders().size(), owner);
        a.transformOwners.resize(a.registry.transforms().size(), owner);
        a.transcoderOwners.resize(a.registry.transcoders().size(), owner);
        a.filterOwners.resize(a.registry.filters().size(), owner);
        a.sampleOwners.resize(a.registry.samples().size(), owner);
    };
    contribute({"arken_file_conversion_v1", &RegisterBuiltInFormats});
    for (const auto& capsule : capsules) contribute(capsule);
    Validate(a);
    return a;
}
std::vector<std::string> SniffFormats(const Registry& registry, Bytes bytes) {
    std::vector<std::string> found;
    for (const auto& info : registry.formats()) {
        if (!info.sniff) continue;
        try {
            if (info.sniff(bytes)) found.push_back(info.id);
        } catch (...) {
            continue;
        }
    }
    return found;
}
} // namespace arken::file_conversion::v1::registry
