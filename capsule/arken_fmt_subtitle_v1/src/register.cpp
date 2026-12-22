#include "detail.hpp"

namespace {
namespace subtitle = arken::fmt::subtitle;
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
namespace detail = subtitle::detail;
using subtitle::Format;
using View = std::string_view;

constexpr const char* encodings = "choice:auto|utf-8|windows-1250|windows-1251|windows-1252|windows-1253|windows-1254|windows-1255"
    "|windows-1256|windows-1257|windows-1258|iso-8859-1";

// ---- content signatures, on at most the first 4 KiB ----
std::string Head(registry::Bytes bytes) {
    std::string text;
    std::size_t at = 0, step = 1;
    if (bytes.size() >= 2 && ((bytes[0] == std::byte{0xFF} && bytes[1] == std::byte{0xFE}) || (bytes[0] == std::byte{0xFE} && bytes[1] == std::byte{0xFF}))) {
        step = 2; at = bytes[0] == std::byte{0xFF} ? 2 : 3;
    } else if (bytes.size() >= 3 && bytes[0] == std::byte{0xEF} && bytes[1] == std::byte{0xBB} && bytes[2] == std::byte{0xBF}) at = 3;
    for (; at < bytes.size() && text.size() < 4096; at += step) text.push_back(static_cast<char>(bytes[at]));
    for (auto& c : text) if (c == '\r') c = '\n';
    return text;
}
template <class Test> bool AnyLine(const std::string& text, int most, Test test) { // among the first non-blank lines
    for (detail::Lines lines(text); !lines.done() && most > 0;) {
        const auto line = detail::Trim(lines.next());
        if (line.empty()) continue;
        --most;
        if (test(line)) return true;
    }
    return false;
}
bool SniffAss(registry::Bytes bytes) {
    return AnyLine(Head(bytes), 20, [](View line) { return detail::SameText(line, "[Script Info]") || detail::SameText(line, "[V4+ Styles]"); });
}
bool SniffSbv(registry::Bytes bytes) {
    return AnyLine(Head(bytes), 1, [](View line) { // three decimals set it apart from SubViewer 2
        std::int64_t a = 0, b = 0;
        const auto comma = line.find(',');
        return detail::CommaTiming(line, a, b) && comma >= 4 && line[comma - 4] == '.';
    });
}
bool SniffTtml(registry::Bytes bytes) {
    const auto text = Head(bytes);
    for (std::size_t at = 0; (at = text.find('<', at)) != std::string::npos; ++at) {
        if (at + 1 >= text.size() || text[at + 1] == '?' || text[at + 1] == '!') continue;
        const auto end = text.find_first_of(" \t\n>/", at + 1);
        const auto name = View(text).substr(at + 1, end == std::string::npos ? end : end - at - 1);
        return name == "tt" || name.ends_with(":tt");
    }
    return false;
}
bool SniffLrc(registry::Bytes bytes) {
    return AnyLine(Head(bytes), 1, [](View line) {
        if (line.size() < 5 || line[0] != '[') return false;
        for (const View key : {View("ti:"), View("ar:"), View("al:"), View("au:"), View("by:"), View("la:"), View("re:"), View("ve:"), View("offset:"), View("length:")})
            if (detail::StartsWithText(line.substr(1), key)) return true;
        std::size_t at = 1;
        std::int64_t ms = 0;
        return detail::Digit(line[1]) && detail::ParseClock(line, at, ".", false, true, ms) && at < line.size() && line[at] == ']';
    });
}
bool SniffMicroDvd(registry::Bytes bytes) {
    return AnyLine(Head(bytes), 1, [](View line) {
        if (detail::SameText(line, "[INFORMATION]") || detail::StartsWithText(line, "{DEFAULT}{")) return true;
        if (line[0] != '{' && line[0] != '[') return false;
        const char close = line[0] == '{' ? '}' : ']';
        const auto end = line.find(close);
        return end != View::npos && end > 1 && detail::Digits(line.substr(1, end - 1)) && end + 1 < line.size() && line[end + 1] == line[0];
    });
}

registry::Decoded Decode(Format format, registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
    subtitle::ReadOptions read;
    if (const auto text = options.text("text_encoding")) read.encoding = *text;
    if (format == Format::microdvd)
        if (const auto text = options.text("fps")) {
            if (text->empty()) return registry::DecodeFailure("invalid_options", "fps must be a frame rate from 1 to 1000 such as 23.976, 25 or 24000/1001.");
            read.fps = *text;
        }
    auto decoded = subtitle::Read(format, source, read, limits);
    registry::Decoded result;
    if (!decoded) { result.failure = std::move(decoded.failure); return result; }
    result.report = std::move(decoded.report);
    result.model = registry::MakeModel(registry::kind::subtitle, std::move(decoded.track));
    return result;
}
const registry::OptionSpec fps{"fps", "text", "23.976", "MicroDVD frame rate, for example 25, 23.976 or 24000/1001. A rate declared in the source file wins over it when reading."};

void AddDecoder(registry::Registry& target, const char* id, Format format, const char* notes) {
    registry::Decoder decoder;
    decoder.format = id; decoder.model = std::string(registry::kind::subtitle); decoder.notes = notes;
    decoder.options = {{"text_encoding", encodings, "auto", "Code page of source text that is neither UTF-8 nor UTF-16; a byte order mark wins."}};
    if (format == Format::microdvd) decoder.options.push_back(fps);
    decoder.run = [format](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) { return Decode(format, source, options, limits); };
    target.addDecoder(std::move(decoder));
}
void AddEncoder(registry::Registry& target, const char* id, Format format, bool lossy, const char* notes) {
    registry::Encoder encoder;
    encoder.format = id; encoder.model = std::string(registry::kind::subtitle); encoder.notes = notes; encoder.lossy = lossy;
    if (format == Format::microdvd) encoder.options = {fps};
    encoder.run = [format](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        subtitle::WriteOptions write;
        if (format == Format::microdvd)
            if (const auto text = options.text("fps")) {
                if (text->empty()) return registry::EncodeFailure("invalid_options", "fps must be a frame rate from 1 to 1000 such as 23.976, 25 or 24000/1001.");
                write.fps = *text;
            }
        return subtitle::Write(format, registry::ModelAs<models::SubtitleTrack>(model), write, limits);
    };
    target.addEncoder(std::move(encoder));
}
void AddFormat(registry::Registry& target, const char* id, const char* name, std::vector<std::string> extensions, const char* mediaType, bool (*sniff)(registry::Bytes)) {
    registry::FormatInfo info;
    info.id = id; info.name = name; info.family = "subtitle"; info.extensions = std::move(extensions); info.mediaType = mediaType; info.sniff = sniff;
    target.addFormat(std::move(info));
}
void AddSample(registry::Registry& target, const char* id, const char* name, View text) {
    registry::Sample sample;
    sample.format = id; sample.name = name;
    for (const char c : text) sample.bytes.push_back(static_cast<std::byte>(c));
    target.addSample(std::move(sample));
}
}

void arken_fmt_subtitle_register(registry::Registry& target) {
    AddFormat(target, "ass", "Advanced SubStation Alpha subtitles", {"ass", "ssa"}, "text/x-ssa", SniffAss);
    AddFormat(target, "sbv", "YouTube SBV captions", {"sbv"}, "text/x-sbv", SniffSbv);
    AddFormat(target, "ttml", "Timed Text Markup Language", {"ttml", "dfxp"}, "application/ttml+xml", SniffTtml);
    AddFormat(target, "lrc", "LRC synchronized lyrics", {"lrc"}, "text/x-lrc", SniffLrc);
    AddFormat(target, "microdvd", "MicroDVD subtitles", {"sub"}, "text/x-microdvd", SniffMicroDvd);

    AddDecoder(target, "srt", Format::srt, "SubRip with missing indices, blank lines, loose time stamps, b/i/u tags; font tags, coordinates and override codes are dropped and counted.");
    AddDecoder(target, "vtt", Format::vtt, "WebVTT cues with b/i/u and the first voice as speaker; settings, identifiers, notes, styles, regions and other tags are dropped and counted.");
    AddDecoder(target, "ass", Format::ass, "ASS v4.00+ and SSA v4 dialogue. Bold, italic and underline from styles and override tags; other tags, drawings, comments and embedded files are dropped and counted.");
    AddDecoder(target, "sbv", Format::sbv, "YouTube SBV; [br] and line breaks.");
    AddDecoder(target, "ttml", Format::ttml, "TTML1/TTML2, IMSC text profile, EBU-TT-D and DFXP: nested par/seq timing, all time expressions, bold, italic and underline; layout, other styling and animation are dropped and counted. Image profiles are rejected.");
    AddDecoder(target, "lrc", Format::lrc, "LRC with repeated tags, ID tags and offset; end times come from the next line and are reported. Word times are dropped and counted.");
    AddDecoder(target, "microdvd", Format::microdvd, "MicroDVD frames (declared rate, else fps), and SubViewer 1/2 and MPL2 text in .sub files. VobSub picture streams are rejected.");

    AddEncoder(target, "srt", Format::srt, true, "UTF-8 SubRip with b/i/u tags. Speakers and language are not carried.");
    AddEncoder(target, "vtt", Format::vtt, false, "WebVTT with b/i/u and voice tags. The language is not carried.");
    AddEncoder(target, "ass", Format::ass, true, "ASS v4.00+ with one default style and b/i/u override tags; times round to 10 ms.");
    AddEncoder(target, "sbv", Format::sbv, true, "Plain cue text and times. Formatting and speakers are not carried.");
    AddEncoder(target, "ttml", Format::ttml, false, "Plain TTML1: one timed paragraph per cue, b/i/u spans, speakers as agents.");
    AddEncoder(target, "lrc", Format::lrc, true, "One tagged line per text line, bare tags for ends; times round to 10 ms. Formatting, speakers and overlapping ends are not carried.");
    AddEncoder(target, "microdvd", Format::microdvd, true, "MicroDVD with the rate declared on frame 1; times round to frames and styles apply to whole lines.");

    registry::Filter filter;
    filter.model = std::string(registry::kind::subtitle);
    filter.options = {{"shift_ms", "integer:-86400000..86400000", "0", "Moves every cue by this many milliseconds; cues that end before zero are dropped and counted."}};
    filter.notes = "Shifts cue times.";
    filter.run = [](const registry::Model& model, const registry::Options& options, const registry::Limits&) {
        std::int64_t shift = 0;
        if (!options.integer("shift_ms", -86'400'000, 86'400'000, shift)) return registry::DecodeFailure("invalid_options", "shift_ms must be a whole number of milliseconds within one day.");
        auto shifted = subtitle::Shift(registry::ModelAs<models::SubtitleTrack>(model), shift);
        registry::Decoded result;
        if (!shifted) { result.failure = std::move(shifted.failure); return result; }
        result.report = std::move(shifted.report);
        result.model = registry::MakeModel(registry::kind::subtitle, std::move(shifted.track));
        return result;
    };
    target.addFilter(std::move(filter));

    AddSample(target, "ass", "v4plus", "[Script Info]\nTitle: Sample\nScriptType: v4.00+\n\n[V4+ Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
        "Style: Default,Arial,20,&H00FFFFFF,&H000000FF,&H00000000,&H00000000,0,0,0,0,100,100,0,0,1,2,2,2,10,10,10,1\n\n[Events]\n"
        "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
        "Dialogue: 0,0:00:01.00,0:00:02.50,Default,Ann,0,0,0,,Hello, {\\b1}world{\\b0}.\\NSecond {\\pos(10,20)\\i1}line{\\i0}\n"
        "Comment: 0,0:00:02.00,0:00:03.00,Default,,0,0,0,,not shown\n"
        "Dialogue: 0,0:00:03.00,0:00:04.00,Default,,0,0,0,,Two\n");
    AddSample(target, "ass", "ssa-v4", "[Script Info]\nScriptType: v4.00\n\n[V4 Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, TertiaryColour, BackColour, Bold, Italic, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, AlphaLevel, Encoding\n"
        "Style: Default,Arial,20,16777215,255,0,0,0,-1,1,2,2,2,10,10,10,0,1\n\n[Events]\n"
        "Format: Marked, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
        "Dialogue: Marked=0,0:00:01.00,0:00:02.50,Default,,0,0,0,,Slanted {\\i0}upright\n");
    AddSample(target, "sbv", "two-cues", "0:00:01.000,0:00:02.500\nHello, world.\nSecond line\n\n0:00:03.000,0:00:04.000\nTwo\n");
    AddSample(target, "ttml", "spans", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<tt xmlns=\"http://www.w3.org/ns/ttml\" xmlns:tts=\"http://www.w3.org/ns/ttml#styling\" xml:lang=\"en\">\n"
        "  <body><div>\n    <p begin=\"1s\" end=\"2.5s\">Hello, <span tts:fontWeight=\"bold\">world</span>.<br/>Second</p>\n"
        "    <p begin=\"00:00:03.000\" dur=\"1s\" tts:color=\"red\">Two</p>\n  </div></body>\n</tt>\n");
    AddSample(target, "ttml", "frames-seq", "<tt xmlns=\"http://www.w3.org/ns/ttml\" xmlns:ttp=\"http://www.w3.org/ns/ttml#parameter\" ttp:frameRate=\"30\" ttp:frameRateMultiplier=\"1000 1001\" xml:lang=\"\">"
        "<body><div begin=\"00:00:10:00\" timeContainer=\"seq\"><p dur=\"30f\">One</p><p dur=\"60f\">Two</p></div></body></tt>");
    AddSample(target, "lrc", "lyrics", "[ti:Sample]\n[ar:Nobody]\n[00:01.00]First line\n[00:03.50][00:09.25]Chorus\n[00:06.00]<00:06.00>Word <00:06.50>times\n[00:12.00]\n");
    AddSample(target, "microdvd", "frames", "{1}{1}25\n{25}{63}Hello, world.|{y:i}Second line\n{75}{100}{c:$0000ff}Two\n");
    AddSample(target, "microdvd", "subviewer2", "[INFORMATION]\n[TITLE]Sample\n[END INFORMATION]\n[SUBTITLE]\n[COLF]&HFFFFFF,[STYLE]bd,[SIZE]18,[FONT]Arial\n"
        "00:00:01.00,00:00:02.50\nHello, world.[br]Second line\n\n00:00:03.00,00:00:04.00\nTwo\n");
}
