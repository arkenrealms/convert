#include "arken_fmt_wavpack_v1/wavpack.hpp"
#include "container.hpp"
#include "md5.hpp"
#include <wavpack.h>
#include <algorithm>
#include <bit>
#include <cstring>

namespace arken::fmt::wavpack {
namespace {
using Bytes = std::span<const std::byte>;
constexpr std::uint32_t kChunkSamples = 1u << 18; // samples (frames * channels) per library call
struct Close { void operator()(WavpackContext* c) const noexcept { WavpackCloseFile(c); } };
using Context = std::unique_ptr<WavpackContext, Close>;

struct Memory {
    Bytes bytes;
    std::size_t at = 0;
};
// Forward-only reader. can_seek is 0, so the library never scans for tags or trailing data:
// everything it would look for has already been found by the block walk.
WavpackStreamReader64 Reader() {
    WavpackStreamReader64 r{};
    r.read_bytes = [](void* id, void* data, std::int32_t count) -> std::int32_t {
        auto& m = *static_cast<Memory*>(id);
        if (count <= 0) return 0;
        const std::size_t n = std::min(static_cast<std::size_t>(count), m.bytes.size() - m.at);
        if (n) std::memcpy(data, m.bytes.data() + m.at, n);
        m.at += n;
        return static_cast<std::int32_t>(n);
    };
    r.write_bytes = [](void*, void*, std::int32_t) -> std::int32_t { return 0; };
    r.get_pos = [](void* id) -> std::int64_t { return static_cast<std::int64_t>(static_cast<Memory*>(id)->at); };
    r.set_pos_abs = [](void*, std::int64_t) { return -1; };
    r.set_pos_rel = [](void*, std::int64_t, int) { return -1; };
    r.push_back_byte = [](void* id, int c) {
        auto& m = *static_cast<Memory*>(id);
        if (!m.at) return -1;
        --m.at;
        return c;
    };
    r.get_length = [](void* id) -> std::int64_t { return static_cast<std::int64_t>(static_cast<Memory*>(id)->bytes.size()); };
    r.can_seek = [](void*) { return 0; };
    r.truncate_here = [](void*) { return -1; };
    r.close = [](void*) { return 0; };
    return r;
}

// Hashes samples as the original file stored them: `qmode` carries WavPack's byte order,
// signedness and channel order bits; zero is the WAV layout (little-endian, unsigned 8-bit).
class Signature {
public:
    Signature(std::uint32_t width, std::uint32_t channels, int qmode, std::vector<std::uint8_t> order)
        : width_(width), channels_(channels), bigEndian_(qmode & QMODE_BIG_ENDIAN),
          unsigned_((qmode & QMODE_UNSIGNED_WORDS) || (width == 1 && !(qmode & QMODE_SIGNED_BYTES))), order_(std::move(order)) {}
    void add(std::span<const std::int32_t> samples) {
        buffer_.resize(samples.size() * width_);
        std::size_t out = 0;
        const std::uint32_t bias = unsigned_ ? 1u << (width_ * 8 - 1) : 0u;
        for (std::size_t frame = 0; frame < samples.size(); frame += channels_)
            for (std::uint32_t c = 0; c < channels_; ++c) {
                const std::uint32_t value = static_cast<std::uint32_t>(samples[frame + (order_.empty() ? c : order_[c])]) + bias;
                for (std::uint32_t i = 0; i < width_; ++i)
                    buffer_[out++] = static_cast<std::uint8_t>(value >> (8 * (bigEndian_ ? width_ - 1 - i : i)));
            }
        hash_.update(buffer_);
    }
    std::array<std::uint8_t, 16> finish() { return hash_.finish(); }
private:
    std::uint32_t width_, channels_;
    bool bigEndian_, unsigned_;
    std::vector<std::uint8_t> order_;
    std::vector<std::uint8_t> buffer_;
    detail::Md5Hash hash_;
};

DecodeResult Fail(Error error) { DecodeResult r; r.error = error; return r; }

DecodeResult Run(Bytes source, const Limits& limits) {
    auto layout = detail::Walk(source, limits);
    if (layout.error != Error::none) return Fail(layout.error);
    Memory memory{source.subspan(layout.firstBlock, layout.blockEnd - layout.firstBlock)};
    auto reader = Reader();
    char message[256] = {};
    // Block checksums are already verified. OPEN_ALT_TYPES exposes the original file's sample layout.
    const Context context(WavpackOpenFileInputEx64(&reader, &memory, nullptr, message, OPEN_ALT_TYPES | OPEN_NO_CHECKSUM, 0));
    if (!context) return Fail(Error::corrupt_stream);
    const auto mode = static_cast<std::uint32_t>(WavpackGetMode(context.get()));
    if (mode & MODE_FLOAT) return Fail(Error::unsupported_float);
    const std::uint32_t channels = layout.channels, width = layout.containerBytes;
    if (WavpackGetNumChannels(context.get()) != static_cast<int>(channels)
        || WavpackGetBytesPerSample(context.get()) != static_cast<int>(width)) return Fail(Error::corrupt_stream);
    const std::uint32_t rate = WavpackGetSampleRate(context.get());
    if (rate == 0 || rate > 0x7fffffffu) return Fail(Error::sample_rate_limit);

    DecodeResult result;
    result.report = layout.report;
    auto& audio = result.audio;
    // The model starts at 4 bits; narrower significant widths keep their zero low bits.
    const std::uint32_t shift = std::min(layout.paddingBits, width * 8 - 4);
    audio.sampleRate = rate; audio.channels = channels; audio.bitsPerSample = width * 8 - shift; audio.frames = layout.frames;
    if (layout.channelMask && (channels <= 2 || *layout.channelMask)) audio.channelMask = layout.channelMask;
    audio.samples.resize(static_cast<std::size_t>(layout.frames * channels));

    std::optional<Signature> signature;
    if (layout.md5) {
        const int qmode = WavpackGetQualifyMode(context.get());
        std::vector<std::uint8_t> order;
        if (qmode & QMODE_REORDERED_CHANS) {
            const std::uint32_t named = WavpackGetChannelLayout(context.get(), nullptr) & 0xff;
            if (named <= channels) {
                order.resize(channels);
                for (std::uint32_t c = 0; c < channels; ++c) order[c] = static_cast<std::uint8_t>(c);
                WavpackGetChannelLayout(context.get(), order.data());
            }
        }
        signature.emplace(width, channels, qmode, std::move(order));
    }
    const std::int64_t low = -(std::int64_t(1) << (width * 8 - 1)), high = -low - 1;
    const std::int32_t padding = shift ? static_cast<std::int32_t>((std::uint32_t(1) << shift) - 1) : 0;
    const std::uint64_t step = std::max<std::uint64_t>(1, kChunkSamples / channels);
    for (std::uint64_t done = 0; done < layout.frames;) {
        const auto frames = static_cast<std::uint32_t>(std::min(step, layout.frames - done));
        const auto chunk = std::span(audio.samples).subspan(static_cast<std::size_t>(done * channels), std::size_t(frames) * channels);
        if (WavpackUnpackSamples(context.get(), chunk.data(), frames) != frames || WavpackGetNumErrors(context.get()))
            return Fail(Error::corrupt_stream);
        if (signature) signature->add(chunk);
        for (auto& sample : chunk) {
            if (sample < low || sample > high || (sample & padding)) return Fail(Error::corrupt_stream);
            sample >>= shift;
        }
        done += frames;
    }
    result.report.lossy = layout.hybrid || WavpackLossyBlocks(context.get());
    if (signature) {
        if (signature->finish() == *layout.md5) {
            result.report.md5 = Md5::verified;
            result.report.lossy = false; // a hybrid file whose budget covered every bit
        } else if (result.report.lossy) result.report.md5 = Md5::not_comparable;
        else return Fail(Error::checksum_mismatch);
    }
    return result;
}

struct Output {
    std::vector<std::byte> bytes;
    std::uint64_t limit = 0;
    Error error = Error::none;
};
int Append(void* id, void* data, std::int32_t count) noexcept {
    auto& out = *static_cast<Output*>(id);
    if (out.error != Error::none || count < 0) return 0;
    if (static_cast<std::uint64_t>(count) > out.limit - out.bytes.size()) { out.error = Error::output_limit; return 0; }
    try {
        const auto* first = static_cast<const std::byte*>(data);
        out.bytes.insert(out.bytes.end(), first, first + count);
        return 1;
    } catch (...) { out.error = Error::allocation_failed; return 0; } // never unwind through C frames
}

EncodeResult Write(const arken::audio::v1::Audio& audio, const Limits& limits) {
    EncodeResult result;
    const auto fail = [](Error error) { EncodeResult r; r.error = error; return r; };
    const std::uint32_t bits = audio.bitsPerSample, channels = audio.channels;
    if (bits < 4 || bits > 32) return fail(Error::unsupported_bit_depth);
    if (channels == 0 || channels > limits.maximumChannels) return fail(Error::channel_limit);
    if (audio.sampleRate == 0 || audio.sampleRate > 0x7fffffffu) return fail(Error::sample_rate_limit);
    if (audio.samples.size() % channels || audio.samples.size() / channels != audio.frames) return fail(Error::invalid_audio);
    if (audio.samples.size() > limits.maximumTotalSamples) return fail(Error::sample_limit);
    if (audio.samples.empty()) return fail(Error::empty_audio); // WavPack has no representation of zero frames
    const std::int64_t low = -(std::int64_t(1) << (bits - 1)), high = -low - 1;
    for (const auto sample : audio.samples)
        if (sample < low || sample > high) return fail(Error::invalid_audio);

    WavpackConfig config{};
    config.bits_per_sample = static_cast<int>(bits);
    config.bytes_per_sample = static_cast<int>((bits + 7) / 8);
    config.num_channels = static_cast<int>(channels);
    config.sample_rate = static_cast<std::int32_t>(audio.sampleRate);
    config.flags = CONFIG_MD5_CHECKSUM | CONFIG_PAIR_UNDEF_CHANS;
    std::uint32_t mask = channels == 1 ? 4u : channels == 2 ? 3u : 0u; // WavPack's "nothing declared"
    if (audio.channelMask) {
        if (std::popcount(*audio.channelMask) > static_cast<int>(channels)) result.channelMaskDropped = true;
        else {
            mask = *audio.channelMask;
            // Not stored, or read back as "none declared": the implied mono and stereo masks, and multichannel zero.
            result.channelMaskDropped = mask == (channels == 1 ? 4u : channels == 2 ? 3u : 0u);
        }
    }
    config.channel_mask = std::bit_cast<std::int32_t>(mask);

    Output output;
    output.limit = limits.maximumOutputBytes;
    const Context context(WavpackOpenFileOutput(Append, &output, nullptr));
    if (!context) return fail(Error::allocation_failed);
    const auto broken = [&] { return fail(output.error != Error::none ? output.error : Error::codec_failed); };
    if (!WavpackSetConfiguration64(context.get(), &config, static_cast<std::int64_t>(audio.frames), nullptr)
        || !WavpackPackInit(context.get())) return broken();
    const auto width = static_cast<std::uint32_t>(config.bytes_per_sample), shift = width * 8 - bits;
    Signature signature(width, channels, 0, {});
    const std::uint64_t step = std::max<std::uint64_t>(1, kChunkSamples / channels);
    std::vector<std::int32_t> chunk;
    for (std::uint64_t done = 0; done < audio.frames;) {
        const auto frames = static_cast<std::uint32_t>(std::min(step, audio.frames - done));
        const auto from = std::span(audio.samples).subspan(static_cast<std::size_t>(done * channels), std::size_t(frames) * channels);
        chunk.assign(from.begin(), from.end());
        for (auto& sample : chunk) sample = static_cast<std::int32_t>(static_cast<std::uint32_t>(sample) << shift);
        signature.add(chunk);
        if (!WavpackPackSamples(context.get(), chunk.data(), frames)) return broken();
        done += frames;
    }
    auto digest = signature.finish();
    if (!WavpackFlushSamples(context.get()) || !WavpackStoreMD5Sum(context.get(), digest.data())
        || !WavpackFlushSamples(context.get()) || output.error != Error::none || WavpackLossyBlocks(context.get())) return broken();
    result.bytes = std::move(output.bytes);
    return result;
}
} // namespace

DecodeResult Decode(Bytes source, const Limits& limits) noexcept {
    try { return Run(source, limits); }
    catch (const std::exception&) { return Fail(Error::allocation_failed); }
}
EncodeResult Encode(const arken::audio::v1::Audio& audio, const Limits& limits) noexcept {
    try { return Write(audio, limits); }
    catch (const std::exception&) { EncodeResult r; r.error = Error::allocation_failed; return r; }
}

std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
        case Error::none: return "none";
        case Error::source_limit: return "source_limit";
        case Error::truncated: return "truncated";
        case Error::wrong_magic: return "wrong_magic";
        case Error::unsupported_version: return "unsupported_version";
        case Error::invalid_header: return "invalid_header";
        case Error::invalid_layout: return "invalid_layout";
        case Error::corrupt_block: return "corrupt_block";
        case Error::unsupported_metadata: return "unsupported_metadata";
        case Error::unsupported_float: return "unsupported_float";
        case Error::unsupported_dsd: return "unsupported_dsd";
        case Error::unsupported_correction_file: return "unsupported_correction_file";
        case Error::no_audio: return "no_audio";
        case Error::channel_limit: return "channel_limit";
        case Error::sample_rate_limit: return "sample_rate_limit";
        case Error::sample_limit: return "sample_limit";
        case Error::metadata_limit: return "metadata_limit";
        case Error::corrupt_stream: return "corrupt_stream";
        case Error::checksum_mismatch: return "checksum_mismatch";
        case Error::unsupported_bit_depth: return "unsupported_bit_depth";
        case Error::invalid_audio: return "invalid_audio";
        case Error::empty_audio: return "empty_audio";
        case Error::output_limit: return "output_limit";
        case Error::allocation_failed: return "allocation_failed";
        case Error::codec_failed: return "codec_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
        case Error::none: return "WavPack audio converted.";
        case Error::source_limit: return "The WavPack file is larger than this conversion admits.";
        case Error::truncated: return "The WavPack file is incomplete: its beginning, some of its audio or its stored signature is missing.";
        case Error::wrong_magic: return "The file is not WavPack audio.";
        case Error::unsupported_version: return "Only WavPack 4 and 5 files are supported; this file uses an older or unknown stream version.";
        case Error::invalid_header: return "The WavPack header is inconsistent.";
        case Error::invalid_layout: return "The WavPack blocks are out of order, overlap or leave a gap.";
        case Error::corrupt_block: return "A WavPack block is damaged.";
        case Error::unsupported_metadata: return "The WavPack file requires a feature this version does not know.";
        case Error::unsupported_float: return "Floating-point WavPack audio is not supported; it is never quantized.";
        case Error::unsupported_dsd: return "DSD (1-bit) WavPack audio is not supported.";
        case Error::unsupported_correction_file: return "This is a WavPack correction file (.wvc); convert the matching .wv file.";
        case Error::no_audio: return "The WavPack file holds no audio.";
        case Error::channel_limit: return "The channel count is zero or above the limit.";
        case Error::sample_rate_limit: return "The sample rate is invalid.";
        case Error::sample_limit: return "The audio is longer than this conversion admits.";
        case Error::metadata_limit: return "The WavPack file holds more or larger tags than this conversion admits.";
        case Error::corrupt_stream: return "The WavPack audio is damaged: it does not decode to its stored checksums.";
        case Error::checksum_mismatch: return "The decoded audio does not match the MD5 signature stored in the file.";
        case Error::unsupported_bit_depth: return "WavPack output needs 4 to 32-bit audio.";
        case Error::invalid_audio: return "The audio samples are inconsistent with their declared format.";
        case Error::empty_audio: return "WavPack cannot store audio without samples.";
        case Error::output_limit: return "The WavPack output is larger than this conversion admits.";
        case Error::allocation_failed: return "There is not enough memory for this WavPack conversion.";
        case Error::codec_failed: return "The WavPack encoder failed.";
    }
    return "WavPack conversion failed.";
}
} // namespace arken::fmt::wavpack
