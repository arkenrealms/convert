#include "arken_fmt_audioauto_v1/audioauto.hpp"
#include "arken_audio_codecs_v1/api.hpp"
#include "arken_fmt_amr_v1/amr.hpp"
#include "arken_fmt_audiofx_v1/audiofx.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <numbers>
#include <stdexcept>

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace audio = arken::audio::v1;
namespace fx = arken::fmt::audiofx;
using audio::Audio;
unsigned checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) throw std::runtime_error(what);
}
registry::Options Opt(std::initializer_list<std::pair<std::string, std::string>> values) {
    registry::Options options;
    for (const auto& [name, value] : values) options.set(name, value);
    return options;
}
std::string Entry(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return {};
}
// Each channel carries its own tone, so a swap or a mix shows.
Audio Tone(std::uint32_t rate, std::uint32_t channels, double seconds, std::uint32_t bits = 16, double base = 1000) {
    Audio out;
    out.sampleRate = rate; out.channels = channels; out.bitsPerSample = bits;
    out.frames = static_cast<std::uint64_t>(std::llround(rate * seconds));
    const double peak = std::ldexp(0.5, static_cast<int>(bits) - 1);
    for (std::uint64_t n = 0; n < out.frames; ++n)
        for (std::uint32_t c = 0; c < channels; ++c)
            out.samples.push_back(static_cast<std::int32_t>(std::lround(peak * std::sin(2 * std::numbers::pi * base * (c + 1) * double(n) / rate))));
    return out;
}
// Amplitude of one frequency relative to full scale, away from the edges.
double Level(const Audio& a, std::uint32_t channel, double hz) {
    double re = 0, im = 0, weight = 0;
    const std::uint64_t skip = a.frames / 8;
    for (std::uint64_t n = skip; n < a.frames - skip; ++n) {
        const double w = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * double(n - skip) / double(a.frames - 2 * skip));
        const double x = w * double(a.samples[static_cast<std::size_t>(n * a.channels + channel)]), t = 2 * std::numbers::pi * hz * double(n) / a.sampleRate;
        re += x * std::cos(t); im += x * std::sin(t); weight += w;
    }
    return 2 * std::hypot(re, im) / weight / std::ldexp(1.0, static_cast<int>(a.bitsPerSample) - 1);
}
void CheckTones(const Audio& decoded, double base, const std::string& what) {
    for (std::uint32_t c = 0; c < decoded.channels; ++c) {
        const double level = Level(decoded, c, base * (c + 1));
        Check(level > 0.45 && level < 0.55, what + ": tone level " + std::to_string(level) + " in channel " + std::to_string(c));
        for (const double off : {0.94, 1.0884, 1.4})
            Check(Level(decoded, c, base * (c + 1) * off) < 0.02, what + ": energy beside the tone");
    }
}
void CheckLength(const Audio& decoded, std::uint64_t frames, std::uint32_t from, std::uint64_t slack, const std::string& what) {
    const auto expected = fx::ResampledFrames(frames, from, decoded.sampleRate);
    Check(decoded.frames + slack >= expected && decoded.frames <= expected + slack,
        what + ": " + std::to_string(decoded.frames) + " frames, expected " + std::to_string(expected));
}

using Encode = audio::EncodeResult (*)(const Audio&, const audio::LossyOptions&, const audio::Limits&) noexcept;
using Decode = audio::DecodeResult (*)(registry::Bytes, const audio::Limits&) noexcept;
unsigned sourceDecodes = 0;
// "pcm" stands for any audio source; the format's own encoder is a stand-in that refuses exactly
// as the built-in one does (same codec call, no preparation) and marks its output in the report.
registry::Registry Registered(const Audio& source) {
    registry::Registry formats;
    formats.addFormat({"pcm", "Test PCM", "audio", {"pcm"}, "audio/x-test", {}});
    formats.addDecoder({"pcm", "audio", {}, [source](registry::Bytes, const registry::Options&, const registry::Limits&) {
        ++sourceDecodes;
        registry::Decoded result;
        result.model = registry::MakeModel("audio", source);
        return result;
    }, {}});
    const auto own = [&](const char* id, Encode encode, std::vector<registry::OptionSpec> specs) {
        formats.addFormat({id, id, "audio", {id}, "audio/x-test", {}});
        formats.addEncoder({id, "audio", std::move(specs), [encode](const registry::Model& model, const registry::Options& options, const registry::Limits&) {
            audio::LossyOptions lossy;
            std::int64_t bitrate = 192;
            (void)options.integer("mp3_bitrate_kbps", 8, 320, bitrate);
            lossy.mp3BitrateKbps = static_cast<std::uint32_t>(bitrate);
            auto encoded = encode(registry::ModelAs<Audio>(model), lossy, {});
            if (!encoded) return registry::EncodeFailure("own_encoder_refused", std::string(audio::ErrorMessage(encoded.error)));
            registry::Encoded result;
            result.bytes = std::move(encoded.bytes);
            result.report = {{"own_encoder", "true"}};
            return result;
        }, {}, true});
    };
    own("opus", audio::EncodeOpus, {{"opus_bitrate_kbps", "integer:6..510", "128", ""}});
    own("mp3", audio::EncodeMp3, {{"mp3_rate_control", "choice:cbr|vbr", "cbr", ""}, {"mp3_bitrate_kbps", "integer:8..320", "192", ""}, {"mp3_vbr_quality", "integer:0..9", "2", ""}});
    own("vorbis", audio::EncodeVorbis, {{"vorbis_quality", "integer:0..100", "50", ""}});
    arken_fmt_amr_register(formats);
    arken_fmt_audioauto_register(formats);
    arken_fmt_audiofx_register(formats);
    return formats;
}
registry::Registry::Conversion Convert(const Audio& source, const char* to, const registry::Options& options = {}, const registry::Limits& limits = {}) {
    static const std::vector<std::byte> bytes(1);
    return Registered(source).convert("pcm", to, bytes, options, limits);
}
Audio Decoded(Decode decode, const registry::Registry::Conversion& converted, const std::string& what) {
    Check(bool(converted), what + ": " + (converted.failure ? converted.failure->code + " " + converted.failure->message : ""));
    Check(converted.lossy, what + ": not marked lossy");
    auto decoded = decode(converted.bytes, {});
    Check(bool(decoded), what + ": output does not decode");
    return std::move(decoded.audio);
}

void Opus() {
    for (const std::uint32_t rate : {5000u, 7350u, 11025u, 22050u, 32000u, 37800u, 44100u, 88200u, 96000u, 192000u, 384000u})
        for (const std::uint32_t channels : {1u, 2u}) {
            const auto what = "opus from " + std::to_string(rate) + " Hz, " + std::to_string(channels) + " channels";
            const auto source = Tone(rate, channels, 0.6);
            const auto converted = Convert(source, "opus");
            const auto decoded = Decoded(audio::DecodeOpus, converted, what);
            Check(decoded.sampleRate == 48000 && decoded.channels == channels, what + ": shape");
            CheckLength(decoded, source.frames, rate, 1, what);
            CheckTones(decoded, 1000, what);
            Check(Entry(converted.report, "resampled_from") == std::to_string(rate) && Entry(converted.report, "resampled_to") == "48000"
                && Entry(converted.report, "lossy_output") == "true" && Entry(converted.report, "own_encoder").empty(), what + ": report");
        }
    // The same bytes as an explicit request, which the format's own encoder then serves; also with dither.
    const auto source = Tone(44100, 2, 0.3);
    for (const char* dither : {"none", "tpdf"}) {
        const auto automatic = Convert(source, "opus", Opt({{"dither", dither}})), requested = Convert(source, "opus", Opt({{"dither", dither}, {"sample_rate", "48000"}}));
        Check(automatic && requested && automatic.bytes == requested.bytes, "opus: differs from an explicit sample_rate");
        Check(Entry(requested.report, "own_encoder") == "true", "opus: explicit rate did not reach the own encoder");
    }
    Check(Convert(source, "opus").bytes == Convert(source, "opus").bytes, "opus: not deterministic");
    // Options reach the codec.
    Check(Convert(source, "opus", Opt({{"opus_bitrate_kbps", "32"}})).bytes.size() < Convert(source, "opus", Opt({{"opus_bitrate_kbps", "256"}})).bytes.size(), "opus: bitrate ignored");
}
void Mp3() {
    struct Case { std::uint32_t from, to; };
    // Default 192 kbps, which only 32 kHz and above define.
    for (const auto& [from, to] : {Case{7350, 32000}, {8000, 32000}, {11025, 44100}, {12000, 48000}, {16000, 32000}, {22050, 44100}, {24000, 48000},
             {37800, 44100}, {44056, 44100}, {47952, 48000}, {64000, 48000}, {88200, 44100}, {96000, 48000}, {176400, 44100}, {192000, 48000}})
        for (const std::uint32_t channels : {1u, 2u}) {
            const auto what = "mp3 from " + std::to_string(from) + " Hz, " + std::to_string(channels) + " channels";
            const auto source = Tone(from, channels, 0.6);
            const auto converted = Convert(source, "mp3");
            const auto decoded = Decoded(audio::DecodeMp3, converted, what);
            Check(decoded.sampleRate == to && Entry(converted.report, "resampled_to") == std::to_string(to), what + ": rate " + std::to_string(decoded.sampleRate));
            CheckLength(decoded, source.frames, from, 1, what);
            CheckTones(decoded, 1000, what);
        }
    // An unusual rate stays low when the bitrate allows it; VBR needs no higher rate.
    Check(Decoded(audio::DecodeMp3, Convert(Tone(7350, 1, 0.3), "mp3", Opt({{"mp3_bitrate_kbps", "64"}})), "mp3 64 kbps").sampleRate == 8000, "mp3: 64 kbps rate");
    Check(Decoded(audio::DecodeMp3, Convert(Tone(18900, 1, 0.3), "mp3", Opt({{"mp3_rate_control", "vbr"}, {"mp3_vbr_quality", "4"}})), "mp3 vbr").sampleRate == 22050, "mp3: vbr rate");
}
void Vorbis() {
    struct Case { std::uint32_t from, to; };
    for (const auto& [from, to] : {Case{220500, 176400}, {352800, 176400}, {384000, 192000}})
        for (const std::uint32_t channels : {1u, 2u}) {
            const auto what = "vorbis from " + std::to_string(from) + " Hz, " + std::to_string(channels) + " channels";
            const auto source = Tone(from, channels, 0.6, 16, 500);
            const auto converted = Convert(source, "vorbis");
            const auto decoded = Decoded(audio::DecodeVorbis, converted, what);
            Check(decoded.sampleRate == to && Entry(converted.report, "resampled_to") == std::to_string(to), what + ": rate " + std::to_string(decoded.sampleRate));
            CheckLength(decoded, source.frames, from, 1, what);
            CheckTones(decoded, 500, what);
        }
}
// The report covers what was done here, also when the audiofx filter ran first and had nothing to do.
void Reports() {
    const auto last = [](const registry::Report& report, std::string_view name) {
        std::string found;
        for (const auto& [key, value] : report)
            if (key == name) found = value;
        return found;
    };
    auto source = Tone(44100, 2, 0.1);
    source.channelMask = 0x3;
    for (const char* to : {"opus", "amr"}) {
        const std::string what = to;
        const auto plain = Convert(source, to), dithered = Convert(source, to, Opt({{"dither", "tpdf"}}));
        Check(plain && last(plain.report, "dither").empty() && last(plain.report, "audio_processing_exact") == "false", what + ": processing report");
        Check(dithered && last(dithered.report, "dither") == "tpdf" && last(dithered.report, "audio_processing_exact") == "false", what + ": dither not reported");
        Check(last(plain.report, "source_channel_mask_replaced") == (what == "amr" ? "true" : ""), what + ": channel mask report");
    }
    const auto widened = Convert(Tone(8000, 1, 0.1, 8), "amr", Opt({{"dither", "tpdf"}}));
    Check(widened && last(widened.report, "dither") == "not_needed" && last(widened.report, "audio_processing_exact") == "true", "amr: exact widening report");
}
// Every rate a source may declare ends in a file, whichever encoder wrote it.
void Sweep() {
    for (const std::uint32_t rate : {1000u, 3000u, 8000u, 8001u, 8999u, 9000u, 10000u, 14999u, 15000u, 18999u, 19000u, 25999u, 26000u, 39999u, 40000u, 49999u, 50000u, 50400u, 200000u, 200001u, 383999u})
        for (const std::uint32_t channels : {1u, 2u})
            for (const char* to : {"opus", "mp3", "vorbis", "amr"}) {
                const auto converted = Convert(Tone(rate, channels, 0.05, 24, 100), to);
                Check(bool(converted), std::string(to) + " refuses " + std::to_string(rate) + " Hz: " + (converted.failure ? converted.failure->message : ""));
            }
}
void Amr() {
    struct Case { std::uint32_t rate, channels, bits; };
    for (const auto& [rate, channels, bits] : {Case{44100, 2, 16}, {44100, 1, 24}, {48000, 2, 24}, {8000, 2, 16}, {8000, 1, 24}, {22050, 1, 8}, {96000, 2, 32}}) {
        const auto what = "amr from " + std::to_string(rate) + " Hz, " + std::to_string(channels) + " channels, " + std::to_string(bits) + " bits";
        auto source = Tone(rate, 1, 1.0, bits, 600);
        if (channels == 2) { // the same tone on both sides survives the mix at full level
            std::vector<std::int32_t> both;
            for (const auto sample : source.samples) both.insert(both.end(), 2, sample);
            source.samples = std::move(both);
            source.channels = 2;
        }
        const auto converted = Convert(source, "amr");
        Check(bool(converted) && converted.lossy, what + ": " + (converted.failure ? converted.failure->message : "not lossy"));
        const auto decoded = arken::fmt::amr::Decode(arken::fmt::amr::Band::narrow, converted.bytes);
        Check(bool(decoded) && decoded.audio.sampleRate == 8000 && decoded.audio.channels == 1 && decoded.audio.frames == 8000, what + ": shape");
        const double level = Level(decoded.audio, 0, 600);
        Check(level > 0.35 && level < 0.65 && Level(decoded.audio, 0, 900) < 0.05, what + ": tone level " + std::to_string(level));
        Check(Entry(converted.report, "resampled_from") == (rate == 8000 ? "" : std::to_string(rate)) && Entry(converted.report, "channels_to") == (channels == 1 ? "" : "1")
            && Entry(converted.report, "bit_depth_to") == (bits == 16 ? "" : "16") && Entry(converted.report, "mode_kbps") == "12.2", what + ": report");
        const auto requested = Convert(source, "amr", Opt({{"sample_rate", "8000"}, {"channels", "1"}, {"bit_depth", "16"}}));
        Check(requested && requested.bytes == converted.bytes, what + ": differs from explicit options");
    }
    const auto source = Tone(44100, 2, 0.5);
    Check(Convert(source, "amr", Opt({{"mode", "4.75"}})).bytes.size() < Convert(source, "amr").bytes.size(), "amr: mode ignored");
    Check(bool(Convert(source, "amr", Opt({{"sample_rate", "8000"}}))), "amr: the downmix left open is not filled in");
}
void ErrorsStay() {
    const auto refused = [](const Audio& source, const char* to, const registry::Options& options, const char* code, const std::string& what) {
        const auto converted = Convert(source, to, options);
        Check(!converted && converted.failure->code == code, what + ": " + (converted.failure ? converted.failure->code : "accepted"));
    };
    // Explicit options are never overridden.
    const auto cd = Tone(44100, 2, 0.1);
    refused(cd, "opus", Opt({{"sample_rate", "44100"}}), "own_encoder_refused", "opus explicit rate");
    refused(cd, "mp3", Opt({{"sample_rate", "96000"}}), "own_encoder_refused", "mp3 explicit rate");
    refused(cd, "vorbis", Opt({{"sample_rate", "384000"}}), "own_encoder_refused", "vorbis explicit rate");
    refused(cd, "amr", Opt({{"sample_rate", "16000"}}), "unsupported_sample_rate", "amr explicit rate");
    refused(cd, "amr", Opt({{"channels", "2"}}), "unsupported_sample_rate", "amr explicit channels");
    refused(cd, "amr", Opt({{"bit_depth", "24"}}), "unsupported_sample_rate", "amr explicit depth");
    // Explicit channels are kept while the rate is filled in.
    Check(Decoded(audio::DecodeOpus, Convert(cd, "opus", Opt({{"channels", "1"}})), "opus explicit channels").channels == 1, "opus: channels not honoured");
    // Not a matter of the rate.
    refused(Tone(48000, 3, 0.1), "opus", {}, "own_encoder_refused", "three channels");
    refused(Tone(44100, 6, 0.1), "opus", {}, "own_encoder_refused", "six channels");
    refused(cd, "opus", Opt({{"opus_bitrate_kbps", "5"}}), "own_encoder_refused", "opus bitrate");
    refused(Tone(48000, 2, 0.1), "mp3", Opt({{"mp3_bitrate_kbps", "56"}}), "own_encoder_refused", "mp3 gapless bitrate");
    refused(Tone(22050, 2, 0.1), "mp3", Opt({{"mp3_bitrate_kbps", "100"}}), "own_encoder_refused", "mp3 bitrate no rate defines");

    // What the own encoder takes never reaches a fallback, and the fallback declines it by itself.
    struct Native { const char* to; std::uint32_t rate; };
    for (const auto& [to, rate] : {Native{"opus", 8000}, {"opus", 12000}, {"opus", 16000}, {"opus", 24000}, {"opus", 48000}, {"mp3", 32000}, {"mp3", 44100}, {"mp3", 48000}, {"vorbis", 4000}, {"vorbis", 44100}, {"vorbis", 192000}}) {
        const auto what = std::string(to) + " at " + std::to_string(rate) + " Hz";
        const auto source = Tone(rate, 2, 0.1);
        sourceDecodes = 0;
        Check(Entry(Convert(source, to).report, "own_encoder") == "true" && sourceDecodes == 1, what + ": own encoder not used");
        registry::Registry only;
        arken_fmt_audioauto_register(only);
        for (const auto& encoder : only.encoders())
            if (encoder.format == to) {
                const auto declined = encoder.run(registry::MakeModel("audio", source), {}, {});
                Check(!declined && declined.failure->code == "audio_preparation_not_needed", what + ": fallback did not decline");
            }
    }
}
// The encoders called directly: malformed options and models, and limits.
void Direct() {
    registry::Registry only;
    arken_fmt_audioauto_register(only);
    Check(only.formats().empty() && only.encoders().size() == 4 && only.filters().empty() && only.samples().empty(), "registered set");
    const auto run = [&](const char* format, const Audio& source, const registry::Options& options = {}, const registry::Limits& limits = {}) {
        for (const auto& encoder : only.encoders())
            if (encoder.format == format) {
                auto result = encoder.run(registry::MakeModel("audio", source), options, limits);
                return result.failure ? result.failure->code : std::string("ok");
            }
        return std::string("missing");
    };
    const auto cd = Tone(44100, 2, 0.1);
    for (const auto& [name, value] : {std::pair{"opus_bitrate_kbps", "511"}, {"opus_bitrate_kbps", "x"}, {"dither", "x"}}) Check(run("opus", cd, Opt({{name, value}})) == "invalid_options", "opus option");
    const auto high = Tone(96000, 2, 0.1);
    for (const auto& [name, value] : {std::pair{"mp3_rate_control", "abr"}, {"mp3_bitrate_kbps", "7"}, {"mp3_vbr_quality", "2"}}) Check(run("mp3", high, Opt({{name, value}})) == "invalid_options", "mp3 option");
    Check(run("mp3", high, Opt({{"mp3_rate_control", "vbr"}, {"mp3_bitrate_kbps", "128"}})) == "invalid_options", "mp3 conflict");
    Check(run("vorbis", Tone(384000, 1, 0.1), Opt({{"vorbis_quality", "101"}})) == "invalid_options", "vorbis option");
    Check(run("amr", cd, Opt({{"mode", "5"}})) == "invalid_options" || run("amr", cd, Opt({{"mode", "5"}})) == "invalid_mode", "amr option");
    { // the codec's options are refused before the audio is processed
        auto broken = cd;
        broken.samples.pop_back();
        Check(run("amr", broken, Opt({{"mode", "5"}})) == run("amr", cd, Opt({{"mode", "5"}})), "amr option checked after the resampling");
    }

    for (const char* format : {"opus", "mp3", "vorbis", "amr"}) {
        const std::string what = format;
        Audio broken = Tone(5000, 2, 0.1);
        broken.samples.pop_back();
        Check(run(format, broken) != "ok", what + ": missing sample accepted");
        broken = Tone(5000, 2, 0.1);
        broken.samples[3] = 40000;
        Check(run(format, broken) != "ok", what + ": sample outside the bit depth accepted");
        broken = Tone(5000, 2, 0.1);
        broken.sampleRate = 0;
        Check(run(format, broken) != "ok", what + ": rate 0 accepted");
        broken.sampleRate = 0xffffffffu;
        Check(run(format, broken) != "ok", what + ": rate 2^32-1 accepted");
        broken = Tone(5000, 2, 0.1);
        broken.channels = 0;
        Check(run(format, broken) != "ok", what + ": no channels accepted");
        const auto source = Tone(384000, 2, 0.1);
        registry::Limits limits;
        limits.maximumOutputBytes = 40;
        Check(run(format, source, {}, limits) == "output_limit", what + ": output limit");
    }
    // 4410 source frames become 4800: the result's samples are what the budget must hold.
    registry::Limits limits;
    limits.maximumModelBytes = 4800 * 2 * 4;
    Check(run("opus", cd, {}, limits) == "ok", "sample budget at its boundary");
    limits.maximumModelBytes -= 4;
    Check(run("opus", cd, {}, limits) == "sample_limit", "sample budget exceeded");
}
// The options are copies of the built-in encoders' declarations; this fails when those change.
void OptionsMatchBuiltIns() {
    std::ifstream file(ARKEN_FMT_CAPSULE_DIR "/../arken_file_conversion_v1/src/formats.cpp", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), {});
    Check(!text.empty(), "built-in registration not found");
    registry::Registry only;
    arken_fmt_audioauto_register(only);
    for (const auto& encoder : only.encoders()) {
        if (encoder.format == "amr") continue; // taken from its owner
        const auto start = text.find("AudioEncoder(target, \"" + encoder.format + "\"");
        Check(start != std::string::npos, encoder.format + ": built-in encoder not found");
        const auto declared = text.substr(start, text.find("generation);", start) - start);
        for (const auto& spec : encoder.options)
            Check(declared.find("{\"" + spec.name + "\", \"" + spec.type + "\", \"" + spec.defaultValue + "\", \"" + spec.description + "\"}") != std::string::npos, spec.name + ": differs from the built-in option");
        const auto count = static_cast<std::size_t>(std::count(declared.begin(), declared.end(), '{'));
        Check(count == encoder.options.size() + 1, encoder.format + ": number of options differs from the built-in encoder");
    }
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(arken::fmt::audioauto::revision).c_str()); return 0; }
    try { Opus(); Mp3(); Vorbis(); Sweep(); Reports(); Amr(); ErrorsStay(); Direct(); OptionsMatchBuiltIns(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("audioauto checks passed: %u\n", checks);
    return 0;
}
