#include "detail.hpp"
#include "minimp3_private.h"
#include <FLAC/stream_decoder.h>
#include <ogg/ogg.h>
#include <opus.h>
#include <opus_multistream.h>
#include <vorbis/codec.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>

namespace arken::fmt::matroska::detail {
namespace {
constexpr std::uint32_t lossyBits = 16;

// Same policy as arken_audio_codecs_v1: round half up of x * 32768, then clip. No dither.
std::int32_t FloatToPcm16(float x) noexcept {
    const double scaled = std::floor(double(x) * 32768.0 + 0.5);
    if (!(scaled >= -32768.0)) return -32768;
    if (scaled > 32767.0) return 32767;
    return std::int32_t(scaled);
}
// Vorbis I order (also Opus family 1) -> WAVE order, and the standard WAVE mask.
struct Layout {
    std::uint8_t order[8];
    std::uint32_t mask;
};
constexpr Layout layouts[9] = {
    {{0}, 0}, {{0}, 0}, {{0, 1}, 0},
    {{0, 2, 1}, 0x7},                  // L C R
    {{0, 1, 2, 3}, 0x33},              // FL FR RL RR
    {{0, 2, 1, 3, 4}, 0x37},           // FL C FR RL RR
    {{0, 2, 1, 5, 3, 4}, 0x3F},        // FL C FR RL RR LFE
    {{0, 2, 1, 6, 5, 3, 4}, 0x70F},    // FL C FR SL SR RC LFE
    {{0, 2, 1, 7, 5, 6, 3, 4}, 0x63F}, // FL C FR SL SR RL RR LFE
};
const unsigned char* Raw(Bytes b) noexcept { return reinterpret_cast<const unsigned char*>(b.data()); }

// ---- A_OPUS ----
constexpr std::uint32_t opusRate = 48000;
constexpr int maximumOpusFrames = 5760; // 120 ms
struct OpusDeleter { void operator()(OpusMSDecoder* d) const noexcept { opus_multistream_decoder_destroy(d); } };

Error DecodeOpus(Context& c) {
    auto& track = c.track;
    const Bytes head = track.codecPrivate;
    std::uint32_t channels = 0, streams = 1, coupled = 0, preSkip = 0;
    int gain = 0;
    std::array<unsigned char, 8> mapping{0, 1};
    const auto delay = SamplesOf(track.codecDelay, opusRate, UINT32_MAX);
    if (head.empty()) { // headerless mono or stereo: the container is all there is
        if (track.channels < 1 || track.channels > 2) return Error::invalid_codec_header;
        channels = std::uint32_t(track.channels);
        coupled = channels - 1;
        preSkip = std::uint32_t(delay);
    } else {
        if (head.size() < 19 || std::memcmp(head.data(), "OpusHead", 8) != 0 || (U8(head, 8) & 0xF0))
            return Error::invalid_codec_header;
        channels = U8(head, 9);
        preSkip = Le16(head, 10);
        gain = std::int16_t(std::uint16_t(Le16(head, 16)));
        const auto family = U8(head, 18);
        if (channels == 0) return Error::invalid_codec_header;
        if (family == 0) {
            if (channels > 2) return Error::invalid_codec_header;
            coupled = channels - 1;
        } else if (family == 1) {
            if (channels > 8 || head.size() < 21 + std::size_t(channels)) return Error::invalid_codec_header;
            streams = U8(head, 19);
            coupled = U8(head, 20);
            if (streams == 0 || coupled > streams || streams + coupled > 255) return Error::invalid_codec_header;
            for (std::uint32_t i = 0; i < channels; ++i) {
                mapping[i] = U8(head, 21 + i);
                if (mapping[i] != 255 && mapping[i] >= streams + coupled) return Error::invalid_codec_header;
            }
        } else {
            return c.fail(Error::unsupported_channel_mapping, "family " + std::to_string(family));
        }
        // CodecDelay carries the same pre-skip in nanoseconds; one sample of rounding is normal.
        if (track.hasCodecDelay) c.result.report.preSkipDiffers = delay > preSkip + 1ull || delay + 1 < preSkip;
    }
    c.leading = preSkip;
    if (const auto error = c.start(opusRate, channels, lossyBits); error != Error::none) return error;
    if (channels > 2) c.result.audio.channelMask = layouts[channels].mask;
    int status = OPUS_OK;
    std::unique_ptr<OpusMSDecoder, OpusDeleter> decoder(opus_multistream_decoder_create(opus_int32(opusRate),
        int(channels), int(streams), int(coupled), mapping.data(), &status));
    if (!decoder || status != OPUS_OK) return status == OPUS_ALLOC_FAIL ? Error::allocation_failed : Error::invalid_codec_header;
    if (opus_multistream_decoder_ctl(decoder.get(), OPUS_SET_GAIN(gain)) != OPUS_OK) return Error::invalid_codec_header;
    std::vector<float> pcm(std::size_t(maximumOpusFrames) * channels);
    const auto* order = layouts[channels].order;
    int last = 960; // duration used to conceal an empty frame before any other is known
    for (const auto& f : track.frames) {
        const auto packet = c.frame(f);
        int n = 0;
        if (packet.empty()) {
            n = opus_multistream_decode_float(decoder.get(), nullptr, 0, pcm.data(), last, 0);
            ++c.result.report.concealedFrames;
        } else {
            n = opus_multistream_decode_float(decoder.get(), Raw(packet), opus_int32(packet.size()), pcm.data(), maximumOpusFrames, 0);
        }
        if (n <= 0) return n == OPUS_ALLOC_FAIL ? Error::allocation_failed : Error::corrupt_stream;
        last = n;
        std::int32_t* out = nullptr;
        if (const auto error = c.grow(f.block, std::uint64_t(n), out); error != Error::none) return error;
        for (int i = 0; i < n; ++i)
            for (std::uint32_t ch = 0; ch < channels; ++ch) *out++ = FloatToPcm16(pcm[std::size_t(i) * channels + order[ch]]);
    }
    return Error::none;
}

// ---- A_VORBIS ----
struct VorbisState {
    vorbis_info info;
    vorbis_comment comment;
    vorbis_dsp_state dsp;
    vorbis_block block;
    bool dspReady = false, blockReady = false;
    VorbisState() noexcept {
        vorbis_info_init(&info);
        vorbis_comment_init(&comment);
    }
    ~VorbisState() {
        if (blockReady) vorbis_block_clear(&block);
        if (dspReady) vorbis_dsp_clear(&dsp);
        vorbis_comment_clear(&comment);
        vorbis_info_clear(&info);
    }
    VorbisState(const VorbisState&) = delete;
    VorbisState& operator=(const VorbisState&) = delete;
};

// CodecPrivate: 0x02, two Xiph-laced sizes, then the identification, comment and setup headers.
bool SplitVorbisHeaders(Bytes data, std::array<Bytes, 3>& headers) noexcept {
    if (data.size() < 3 || U8(data, 0) != 2) return false;
    std::size_t p = 1;
    std::array<std::size_t, 2> sizes{};
    for (auto& size : sizes)
        for (std::uint8_t part = 255; part == 255;) {
            if (p >= data.size()) return false;
            part = U8(data, p++);
            size += part;
        }
    if (sizes[0] > data.size() - p || sizes[1] > data.size() - p - sizes[0]) return false;
    headers[0] = data.subspan(p, sizes[0]);
    headers[1] = data.subspan(p + sizes[0], sizes[1]);
    headers[2] = data.subspan(p + sizes[0] + sizes[1]);
    return true;
}

Error DecodeVorbis(Context& c) {
    auto& track = c.track;
    std::array<Bytes, 3> headers;
    if (!SplitVorbisHeaders(track.codecPrivate, headers)) return Error::invalid_codec_header;
    VorbisState v;
    ogg_packet op{};
    op.granulepos = -1; // trimming is ours
    const auto load = [&op](Bytes b) {
        op.packet = const_cast<unsigned char*>(Raw(b)); // libvorbis only reads through it
        op.bytes = long(b.size());
    };
    for (std::size_t i = 0; i < 3; ++i) {
        if (i == 2 && !VorbisSetupBounded(headers[2])) return Error::invalid_codec_header;
        load(headers[i]);
        op.b_o_s = i == 0;
        if (vorbis_synthesis_headerin(&v.info, &v.comment, &op) != 0) return Error::invalid_codec_header;
        if (i == 0) {
            if (v.info.channels < 1 || v.info.rate < 1) return Error::invalid_codec_header;
            if (const auto error = c.start(std::uint64_t(v.info.rate), std::uint64_t(v.info.channels), lossyBits); error != Error::none) return error;
        }
    }
    op.b_o_s = 0;
    const auto channels = c.result.audio.channels;
    if (channels > 2) c.result.audio.channelMask = layouts[channels].mask;
    c.result.report.droppedComments = std::uint32_t(v.comment.comments);
    c.leading = SamplesOf(track.codecDelay, c.result.audio.sampleRate, UINT32_MAX);
    if (vorbis_synthesis_init(&v.dsp, &v.info) != 0) return Error::invalid_codec_header;
    v.dspReady = true;
    if (vorbis_block_init(&v.dsp, &v.block) != 0) return Error::allocation_failed;
    v.blockReady = true;
    const auto* order = layouts[channels].order;
    bool firstPacket = true;
    for (const auto& f : track.frames) {
        const auto packet = c.frame(f);
        if (packet.empty()) return Error::corrupt_stream;
        load(packet);
        if (firstPacket && c.leading != 0) {
            // The first half-window primes overlap/add and supplies no PCM.
            // Only the remaining delay needs trimming from decoded samples.
            const auto blockSize = vorbis_packet_blocksize(&v.info, &op);
            if (blockSize <= 0) return Error::corrupt_stream;
            c.leading -= std::min(c.leading, static_cast<std::uint64_t>(blockSize / 2));
        }
        firstPacket = false;
        if (vorbis_synthesis(&v.block, &op) != 0 || vorbis_synthesis_blockin(&v.dsp, &v.block) != 0) return Error::corrupt_stream;
        float** pcm = nullptr;
        for (int n = 0; (n = vorbis_synthesis_pcmout(&v.dsp, &pcm)) > 0;) {
            std::int32_t* out = nullptr;
            if (const auto error = c.grow(f.block, std::uint64_t(n), out); error != Error::none) return error;
            for (int i = 0; i < n; ++i)
                for (std::uint32_t ch = 0; ch < channels; ++ch) *out++ = FloatToPcm16(pcm[order[ch]][i]);
            vorbis_synthesis_read(&v.dsp, n);
        }
    }
    return Error::none;
}

// ---- A_FLAC ----
struct FlacState {
    Context& context;
    std::array<unsigned char, 42> head{}; // "fLaC" and a STREAMINFO block without a sample total
    std::size_t headAt = 0, frame = 0, frameAt = 0;
    std::size_t decodedFrames = 0;
    Error error = Error::none;
    void fail(Error e) noexcept { if (error == Error::none) error = e; }
};
struct FlacDeleter { void operator()(FLAC__StreamDecoder* d) const noexcept { FLAC__stream_decoder_delete(d); } };

FLAC__StreamDecoderReadStatus FlacRead(const FLAC__StreamDecoder*, FLAC__byte buffer[], std::size_t* bytes, void* client) noexcept {
    auto& s = *static_cast<FlacState*>(client);
    std::size_t done = 0;
    while (done < *bytes) {
        if (s.headAt < s.head.size()) {
            const auto n = std::min(*bytes - done, s.head.size() - s.headAt);
            std::memcpy(buffer + done, s.head.data() + s.headAt, n);
            s.headAt += n;
            done += n;
            continue;
        }
        const auto& frames = s.context.track.frames;
        if (s.frame == frames.size()) break;
        const auto packet = s.context.frame(frames[s.frame]);
        const auto n = std::min(*bytes - done, packet.size() - s.frameAt);
        if (n) std::memcpy(buffer + done, packet.data() + s.frameAt, n);
        done += n;
        s.frameAt += n;
        if (s.frameAt == packet.size()) {
            ++s.frame;
            s.frameAt = 0;
        }
    }
    *bytes = done;
    return done ? FLAC__STREAM_DECODER_READ_STATUS_CONTINUE : FLAC__STREAM_DECODER_READ_STATUS_END_OF_STREAM;
}
FLAC__bool FlacAtEnd(const FLAC__StreamDecoder*, void* client) noexcept {
    const auto& s = *static_cast<FlacState*>(client);
    return s.headAt == s.head.size() && s.frame == s.context.track.frames.size();
}
FLAC__StreamDecoderWriteStatus FlacWrite(const FLAC__StreamDecoder*, const FLAC__Frame* frame,
    const FLAC__int32* const buffer[], void* client) noexcept {
    auto& s = *static_cast<FlacState*>(client);
    const auto abort = [&](Error e) {
        s.fail(e);
        return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
    };
    if (s.error != Error::none) return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
    auto& context = s.context;
    const auto& header = frame->header;
    const auto& audio = context.result.audio;
    if (header.channels != audio.channels || header.bits_per_sample != audio.bitsPerSample || header.sample_rate != audio.sampleRate)
        return abort(Error::format_change);
    // The Matroska mapping stores exactly one FLAC frame per codec frame.
    if (s.decodedFrames >= context.track.frames.size()) return abort(Error::corrupt_stream);
    const auto block = context.track.frames[s.decodedFrames++].block;
    try {
        std::int32_t* out = nullptr;
        if (const auto error = context.grow(block, header.blocksize, out); error != Error::none) return abort(error);
        const std::int64_t high = (std::int64_t(1) << (audio.bitsPerSample - 1)) - 1, low = -high - 1;
        for (std::uint32_t i = 0; i < header.blocksize; ++i)
            for (std::uint32_t ch = 0; ch < header.channels; ++ch) {
                const auto sample = buffer[ch][i];
                if (sample < low || sample > high) return abort(Error::corrupt_stream);
                *out++ = sample;
            }
    } catch (...) {
        return abort(Error::allocation_failed);
    }
    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}
void FlacError(const FLAC__StreamDecoder*, FLAC__StreamDecoderErrorStatus, void* client) noexcept {
    static_cast<FlacState*>(client)->fail(Error::corrupt_stream);
}

// "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x..." as the reference flac tool writes it.
void FlacComments(Bytes b, Context& c) {
    if (b.size() < 8) return;
    std::size_t p = 4;
    const std::uint64_t vendor = Le32(b, 0);
    if (vendor > b.size() - 8) return;
    p += std::size_t(vendor);
    const std::uint32_t count = Le32(b, p);
    p += 4;
    constexpr std::string_view field = "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0X";
    for (std::uint32_t i = 0; i < count && b.size() - p >= 4; ++i) {
        const std::uint64_t length = Le32(b, p);
        p += 4;
        if (length > b.size() - p) return;
        const auto entry = b.subspan(p, std::size_t(length));
        p += std::size_t(length);
        bool isMask = entry.size() > field.size() && entry.size() <= field.size() + 8;
        for (std::size_t k = 0; isMask && k < field.size(); ++k) {
            auto ch = char(U8(entry, k));
            if (ch >= 'a' && ch <= 'z') ch = char(ch - 'a' + 'A');
            isMask = ch == field[k];
        }
        std::uint32_t mask = 0;
        for (std::size_t k = field.size(); isMask && k < entry.size(); ++k) {
            const auto ch = char(U8(entry, k));
            const int digit = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
                : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
            isMask = digit >= 0;
            mask = (mask << 4) | std::uint32_t(digit & 15);
        }
        if (isMask) c.result.audio.channelMask = mask;
        else ++c.result.report.droppedComments;
    }
}

// CRC-16 (polynomial 0x8005, MSB first) over a whole FLAC frame including its footer is zero.
// Checked before libFLAC sees a frame, so damaged data never reaches its predictor arithmetic.
constexpr auto crcTable = [] {
    std::array<std::uint16_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t crc = i << 8;
        for (int bit = 0; bit < 8; ++bit) crc = (crc & 0x8000) ? (crc << 1) ^ 0x8005 : crc << 1;
        table[i] = std::uint16_t(crc);
    }
    return table;
}();
bool FlacFrameIntact(Bytes packet) noexcept {
    std::uint32_t crc = 0;
    for (const auto b : packet) crc = ((crc << 8) & 0xFFFF) ^ crcTable[(crc >> 8) ^ std::to_integer<std::uint32_t>(b)];
    return crc == 0;
}

Error DecodeFlac(Context& c) {
    Bytes data = c.track.codecPrivate;
    Bytes info;
    if (data.size() == 34) { // a bare STREAMINFO, as some old muxers wrote
        info = data;
    } else {
        if (data.size() < 4 + 4 + 34 || std::memcmp(data.data(), "fLaC", 4) != 0) return Error::invalid_codec_header;
        std::size_t p = 4;
        for (bool last = false; !last && p < data.size();) {
            if (data.size() - p < 4) return Error::invalid_codec_header;
            last = (U8(data, p) & 0x80) != 0;
            const auto type = U8(data, p) & 0x7F;
            const auto length = Be24(data, p + 1);
            p += 4;
            if (type == 127 || length > data.size() - p || (type == 0) != info.empty() || (type == 0 && length != 34))
                return Error::invalid_codec_header;
            const auto body = data.subspan(p, length);
            if (type == 0) info = body;
            else if (type == 4) FlacComments(body, c);
            else if (type != 1) ++c.result.report.droppedMetadataBlocks;
            p += length;
        }
    }
    const std::uint32_t rate = Be24(info, 10) >> 4, channels = ((U8(info, 12) >> 1) & 7u) + 1,
        bits = (((U8(info, 12) & 1u) << 4) | (U8(info, 13) >> 4)) + 1;
    const std::uint64_t total = (std::uint64_t(U8(info, 13) & 15u) << 32) | Be32(info, 14);
    if (bits < 4) return Error::unsupported_bit_depth;
    if (const auto error = c.start(rate, channels, bits); error != Error::none) return error;
    c.leading = SamplesOf(c.track.codecDelay, rate, UINT32_MAX);
    for (const auto& f : c.track.frames) {
        const auto packet = c.frame(f);
        if (packet.size() < 2 || U8(packet, 0) != 0xFF || (U8(packet, 1) & 0xFE) != 0xF8 || !FlacFrameIntact(packet)) return Error::corrupt_stream;
    }
    FlacState state{c};
    std::memcpy(state.head.data(), "fLaC\x80\x00\x00\x22", 8);
    std::memcpy(state.head.data() + 8, info.data(), 34);
    // libFLAC stops at the declared total; a cut or joined track may hold more or fewer.
    state.head[8 + 13] &= 0xF0;
    std::memset(state.head.data() + 8 + 14, 0, 4);
    std::unique_ptr<FLAC__StreamDecoder, FlacDeleter> decoder(FLAC__stream_decoder_new());
    if (!decoder) return Error::allocation_failed;
    auto* d = decoder.get();
    if (!FLAC__stream_decoder_set_md5_checking(d, true)
        || FLAC__stream_decoder_init_stream(d, FlacRead, nullptr, nullptr, nullptr, FlacAtEnd, FlacWrite, nullptr, FlacError, &state)
            != FLAC__STREAM_DECODER_INIT_STATUS_OK)
        return Error::codec_failed;
    const bool processed = FLAC__stream_decoder_process_until_end_of_stream(d);
    const auto end = FLAC__stream_decoder_get_state(d);
    if (state.error != Error::none) return state.error;
    if (!processed || end != FLAC__STREAM_DECODER_END_OF_STREAM)
        return end == FLAC__STREAM_DECODER_MEMORY_ALLOCATION_ERROR ? Error::allocation_failed : Error::corrupt_stream;
    const bool matches = FLAC__stream_decoder_finish(d); // compares the MD5
    if (state.decodedFrames != c.track.frames.size()) return Error::corrupt_stream;
    const std::uint64_t decoded = c.result.audio.samples.size() / channels;
    c.result.report.flacLengthDiffers = total != 0 && total != decoded;
    // Every frame carries its own CRC. The MD5 covers the original stream, so it can only be
    // held against a track of the original length.
    if (!matches && !c.result.report.flacLengthDiffers) return Error::checksum_mismatch;
    return Error::none;
}

// ---- A_MPEG/L2, A_MPEG/L3 ----
struct MpegHeader { std::uint32_t version, layer, rate, channels, bytes, samples; bool crc; };

bool ParseMpeg(Bytes b, std::size_t p, MpegHeader& h) noexcept {
    static constexpr std::uint16_t kbps[3][15] = { // MPEG-1 II, MPEG-1 III, MPEG-2/2.5 II and III
        {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
        {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},
        {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}};
    static constexpr std::uint32_t rates[3] = {44100, 48000, 32000};
    const auto b1 = U8(b, p + 1), b2 = U8(b, p + 2), b3 = U8(b, p + 3);
    if (U8(b, p) != 0xFF || (b1 & 0xE0) != 0xE0) return false;
    const std::uint32_t versionBits = (b1 >> 3) & 3u, layerBits = (b1 >> 1) & 3u, bitrate = b2 >> 4, rate = (b2 >> 2) & 3u;
    if (versionBits == 1 || (layerBits != 1 && layerBits != 2) || bitrate == 0 || bitrate == 15 || rate == 3) return false;
    h.version = versionBits == 3 ? 0 : versionBits == 2 ? 1 : 2;
    if (h.version == 2 && layerBits == 2) return false; // MPEG-2.5 exists for Layer III only
    h.layer = 4 - layerBits;
    h.rate = rates[rate] >> h.version;
    h.channels = (b3 >> 6) == 3 ? 1 : 2;
    h.crc = (b1 & 1) == 0;
    const bool half = h.version != 0 && h.layer == 3;
    h.samples = half ? 576 : 1152;
    h.bytes = h.samples / 8 * 1000 * kbps[h.version ? 2 : h.layer - 2][bitrate] / h.rate + ((b2 >> 1) & 1u);
    return true;
}

Error DecodeMpeg(Context& c) {
    auto& track = c.track;
    // The elementary stream: codec frames normally hold one MPEG frame each, but A_MS/ACM
    // tracks may split them anywhere, so frames are walked over the joined bytes.
    std::uint64_t total = 0;
    for (const auto& f : track.frames) total += f.size;
    std::vector<std::byte> joined;
    joined.reserve(std::size_t(total));
    std::vector<std::uint64_t> ends;
    ends.reserve(track.frames.size());
    for (const auto& f : track.frames) {
        const auto packet = c.frame(f);
        joined.insert(joined.end(), packet.begin(), packet.end());
        ends.push_back(joined.size());
    }
    const Bytes b = joined;
    auto decoder = std::make_unique<mp3dec_t>();
    std::memset(decoder.get(), 0, sizeof(mp3dec_t));
    mp3dec_init(decoder.get());
    std::array<mp3d_sample_t, MINIMP3_MAX_SAMPLES_PER_FRAME> pcm{};
    std::array<std::uint8_t, 2048> frame{}; // zero padded: minimp3 reads a few bytes ahead
    MpegHeader first{};
    std::size_t owner = 0;
    for (std::size_t p = 0; p < b.size();) {
        while (ends[owner] <= p) ++owner;
        MpegHeader h{};
        if (b.size() - p < 4) return Error::truncated;
        if (!ParseMpeg(b, p, h)) {
            const bool sync = U8(b, p) == 0xFF && (U8(b, p + 1) & 0xE0) == 0xE0;
            if (sync && ((U8(b, p + 1) >> 1) & 3) == 3) return c.fail(Error::unsupported_codec, "MPEG audio Layer I");
            if (sync && (U8(b, p + 2) >> 4) == 0) return c.fail(Error::unsupported_codec, "free-format MPEG audio");
            return Error::corrupt_stream;
        }
        if (h.bytes > b.size() - p) return Error::truncated;
        if (h.bytes < 48 && h.bytes < 4u + (h.crc ? 2u : 0u) + (h.layer == 3 ? 9u : 0u)) return Error::corrupt_stream;
        if (first.rate == 0) {
            first = h;
            if (const auto error = c.start(h.rate, h.channels, lossyBits); error != Error::none) return error;
            c.leading = SamplesOf(track.codecDelay, h.rate, UINT32_MAX);
        } else if (h.rate != first.rate || h.channels != first.channels || h.layer != first.layer) {
            return Error::format_change;
        }
        frame.fill(0);
        std::memcpy(frame.data(), b.data() + p, h.bytes);
        if (h.layer == 3) {
            const std::size_t at = 4 + (h.crc ? 2 : 0) + (h.version == 0 ? (h.channels == 1 ? 17 : 32) : (h.channels == 1 ? 9 : 17));
            if (at + 4 <= h.bytes && (!std::memcmp(frame.data() + at, "Xing", 4) || !std::memcmp(frame.data() + at, "Info", 4)))
                ++c.result.report.infoFrames;
        }
        mp3dec_frame_info_t info{};
        const int n = mp3dec_decode_frame(decoder.get(), frame.data(), int(h.bytes), pcm.data(), &info);
        if (info.frame_bytes != int(h.bytes)) return Error::corrupt_stream;
        if (n == 0) {
            // header[0] is cleared when the side information itself is invalid; otherwise the
            // frame needs bit-reservoir bytes from frames that a cut removed.
            if (decoder->header[0] == 0 || h.layer != 3) return Error::corrupt_stream;
            pcm.fill(0);
            ++c.result.report.silencedFrames;
        } else if (std::uint32_t(n) != h.samples) {
            return Error::corrupt_stream;
        }
        std::int32_t* out = nullptr;
        if (const auto error = c.grow(track.frames[owner].block, h.samples, out); error != Error::none) return error;
        std::copy_n(pcm.begin(), h.samples * h.channels, out);
        p += h.bytes;
    }
    return first.rate ? Error::none : Error::no_audio_data;
}

// ---- A_PCM/INT ----
Error DecodePcm(Context& c, std::uint32_t bits, bool big, double samplingFrequency, std::uint64_t channelCount) {
    if (bits != 8 && bits != 16 && bits != 24 && bits != 32) return Error::unsupported_bit_depth;
    if (!(samplingFrequency >= 1.0 && samplingFrequency <= 1e9) || samplingFrequency != std::floor(samplingFrequency))
        return Error::sample_rate_limit;
    if (const auto error = c.start(std::uint64_t(samplingFrequency), channelCount, bits); error != Error::none) return error;
    const auto channels = c.result.audio.channels;
    c.leading = SamplesOf(c.track.codecDelay, c.result.audio.sampleRate, UINT32_MAX);
    const std::uint32_t width = bits / 8, stride = width * channels;
    std::uint64_t total = 0;
    for (const auto& f : c.track.frames) {
        if (f.size % stride) return Error::corrupt_stream;
        total += f.size / stride;
    }
    if (total * channels > c.limits.maximumTotalSamples + 2ull * channels * c.result.audio.sampleRate) return Error::sample_limit;
    c.result.audio.samples.reserve(std::size_t(total * channels));
    for (const auto& f : c.track.frames) {
        const auto packet = c.frame(f);
        std::int32_t* out = nullptr;
        if (const auto error = c.grow(f.block, f.size / stride, out); error != Error::none) return error;
        for (std::size_t p = 0; p < packet.size(); p += width) {
            std::uint32_t value = 0;
            for (std::uint32_t i = 0; i < width; ++i)
                value |= std::uint32_t(U8(packet, p + i)) << (8 * (big ? width - 1 - i : i));
            if (width == 1) {
                *out++ = std::int32_t(value) - 128; // 8-bit PCM is unsigned
            } else {
                const auto shift = 32 - bits;
                *out++ = std::int32_t(value << shift) >> shift;
            }
        }
    }
    return Error::none;
}

// ---- A_MS/ACM: CodecPrivate is a WAVEFORMATEX ----
struct WaveFormat {
    std::uint32_t tag, channels, rate, align, bits;
    std::optional<std::uint32_t> mask; // zero is a legitimate "no assignment" mask
};
bool ParseWaveFormat(Bytes b, WaveFormat& w) noexcept {
    if (b.size() < 16) return false;
    w = {Le16(b, 0), Le16(b, 2), Le32(b, 4), Le16(b, 12), Le16(b, 14), std::nullopt};
    if (w.tag != 0xFFFE) return true;
    if (b.size() < 40) return false;
    w.mask = Le32(b, 20);
    static constexpr unsigned char guidTail[14] = {0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
    if (std::memcmp(b.data() + 26, guidTail, sizeof guidTail) != 0) return false;
    w.tag = Le16(b, 24);
    return true;
}
Error DecodeAcm(Context& c) {
    WaveFormat w{};
    if (!ParseWaveFormat(c.track.codecPrivate, w)) return Error::invalid_codec_header;
    switch (w.tag) {
    case 1: {
        if (w.align != w.channels * ((w.bits + 7) / 8)) return Error::invalid_codec_header;
        const auto error = DecodePcm(c, w.bits, false, double(w.rate), w.channels);
        if (error == Error::none && w.mask) c.result.audio.channelMask = w.mask;
        return error;
    }
    case 3: return Error::unsupported_float;
    case 0x50: case 0x55:
        c.result.report.lossy = true;
        return DecodeMpeg(c);
    default: return c.fail(Error::unsupported_codec, "A_MS/ACM format tag " + std::to_string(w.tag));
    }
}
bool IsPcmFloat(std::string_view id) noexcept { return id == "A_PCM/FLOAT/IEEE" || id == "A_PCM/FLOAT"; }
} // namespace

Error CheckCodec(Context& c) {
    const std::string_view id = c.track.codecId;
    if (IsPcmFloat(id)) return Error::unsupported_float;
    for (const std::string_view known : {"A_OPUS", "A_OPUS/EXPERIMENTAL", "A_VORBIS", "A_FLAC", "A_MPEG/L3", "A_MPEG/L2",
             "A_PCM/INT/LIT", "A_PCM/INT/BIG", "A_MS/ACM"})
        if (id == known) return Error::none;
    return c.fail(Error::unsupported_codec, c.result.report.codecId);
}

Error DecodeTrack(Context& c) {
    const std::string_view id = c.track.codecId;
    auto& report = c.result.report;
    if (id == "A_PCM/INT/LIT" || id == "A_PCM/INT/BIG")
        return DecodePcm(c, std::uint32_t(std::min<std::uint64_t>(c.track.bitDepth, 255)), id == "A_PCM/INT/BIG",
            c.track.samplingFrequency, c.track.channels);
    if (id == "A_FLAC") return DecodeFlac(c);
    if (id == "A_MS/ACM") return DecodeAcm(c);
    report.lossy = true;
    if (id == "A_VORBIS") return DecodeVorbis(c);
    if (id == "A_MPEG/L3" || id == "A_MPEG/L2") return DecodeMpeg(c);
    return DecodeOpus(c);
}
} // namespace arken::fmt::matroska::detail
