#include "detail.hpp"

namespace arken::fmt::subtitle {
using namespace detail;
ReadResult Read(Format format, registry::Bytes source, const ReadOptions& options, const registry::Limits& limits) noexcept {
    ReadResult result;
    const auto fail = [&](std::string code, std::string message) {
        result.failure = registry::Failure{std::move(code), std::move(message)};
        result.track = {}; result.report.clear();
        return result;
    };
    try {
        if (source.empty()) return fail("empty_source", "The source file is empty.");
        if (source.size() > limits.maximumSourceBytes) return fail("source_limit", "The source file is larger than this conversion admits.");
        Notes notes;
        if (format == Format::microdvd && source.size() >= 4 && source[0] == std::byte{0} && source[1] == std::byte{0}
            && source[2] == std::byte{1} && source[3] == std::byte{0xBA})
            return fail("unsupported_variant", "This .sub file is a VobSub picture stream; only text subtitles are read.");
        const auto text = DecodeText(source, options.encoding, format == Format::ttml, notes);
        Collector cues(limits, notes);
        Source input{text, options, limits, notes, cues};
        switch (format) {
            case Format::srt: ReadSrt(input); break;
            case Format::vtt: ReadVtt(input); break;
            case Format::ass: ReadAss(input); break;
            case Format::sbv: ReadSbv(input); break;
            case Format::ttml: ReadTtml(input); break;
            case Format::lrc: ReadLrc(input); break;
            case Format::microdvd: ReadMicroDvd(input); break;
        }
        cues.finish();
        result.track = std::move(cues.track);
        result.report.emplace_back("cues", std::to_string(result.track.cues.size()));
        auto report = notes.report();
        result.report.insert(result.report.end(), report.begin(), report.end());
        return result;
    } catch (const Problem& problem) {
        return fail(problem.code, problem.message);
    } catch (const std::bad_alloc&) {
        return fail("allocation_failed", "The conversion ran out of memory.");
    } catch (...) {
        return fail("internal_failure", "The subtitle conversion failed unexpectedly.");
    }
}

registry::Encoded Write(Format format, const models::SubtitleTrack& track, const WriteOptions& options, const registry::Limits& limits) noexcept {
    try {
        if (track.cues.empty()) return registry::EncodeFailure("no_cues", "There is no cue to write.");
        if (track.cues.size() > limits.maximumItems) return registry::EncodeFailure("item_limit", "There are more cues than this conversion admits.");
        std::int64_t previous = 0;
        for (const auto& cue : track.cues) {
            if (cue.startMilliseconds < previous || cue.endMilliseconds <= cue.startMilliseconds || cue.endMilliseconds > 2 * maximumMilliseconds)
                return registry::EncodeFailure("invalid_model", "The cue times are out of order or out of range.");
            if (cue.speaker.find_first_of("\r\n") != std::string::npos || cue.text.size() > 16 * maximumCueBytes)
                return registry::EncodeFailure("invalid_model", "A cue breaks the subtitle model's rules.");
            previous = cue.startMilliseconds;
        }
        Notes notes;
        Target target{track, options, limits, notes, {}};
        switch (format) {
            case Format::srt: WriteSrt(target); break;
            case Format::vtt: WriteVtt(target); break;
            case Format::ass: WriteAss(target); break;
            case Format::sbv: WriteSbv(target); break;
            case Format::ttml: WriteTtml(target); break;
            case Format::lrc: WriteLrc(target); break;
            case Format::microdvd: WriteMicroDvd(target); break;
        }
        target.check();
        registry::Encoded result;
        const auto* data = reinterpret_cast<const std::byte*>(target.out.data());
        result.bytes.assign(data, data + target.out.size());
        result.report = notes.report();
        // WebVTT and TTML hold the whole model except for what was just counted.
        if ((format == Format::vtt || format == Format::ttml) && !result.report.empty()) result.report.emplace_back("lossy_output", "true");
        return result;
    } catch (const Problem& problem) {
        return registry::EncodeFailure(problem.code, problem.message);
    } catch (const std::bad_alloc&) {
        return registry::EncodeFailure("allocation_failed", "The conversion ran out of memory.");
    } catch (...) {
        return registry::EncodeFailure("internal_failure", "The subtitle conversion failed unexpectedly.");
    }
}

ReadResult Shift(const models::SubtitleTrack& track, std::int64_t milliseconds) noexcept {
    ReadResult result;
    try {
        if (milliseconds < -maximumMilliseconds || milliseconds > maximumMilliseconds) {
            result.failure = registry::Failure{"invalid_options", "shift_ms is out of range."};
            return result;
        }
        std::uint64_t dropped = 0, clamped = 0;
        result.track.language = track.language;
        for (const auto& cue : track.cues) {
            if (cue.endMilliseconds + milliseconds <= 0) { ++dropped; continue; }
            auto moved = cue;
            moved.endMilliseconds += milliseconds;
            moved.startMilliseconds += milliseconds;
            if (moved.startMilliseconds < 0) { moved.startMilliseconds = 0; ++clamped; }
            result.track.cues.push_back(std::move(moved));
        }
        if (result.track.cues.empty()) {
            result.failure = registry::Failure{"no_cues", "shift_ms moves every cue before the start."};
            return result;
        }
        result.report.emplace_back("shifted_ms", std::to_string(milliseconds));
        if (dropped) result.report.emplace_back("shifted_cues_dropped", std::to_string(dropped));
        if (clamped) result.report.emplace_back("shifted_starts_clamped", std::to_string(clamped));
        return result;
    } catch (...) {
        result = {};
        result.failure = registry::Failure{"allocation_failed", "The conversion ran out of memory."};
        return result;
    }
}
} // namespace arken::fmt::subtitle
