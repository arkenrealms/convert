#include "arken_fmt_subtitle_v1/subtitle.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
namespace st = arken::fmt::subtitle;
namespace registry = arken::file_conversion::v1::registry;
namespace models = arken::file_conversion::v1::models;
using st::Format;
constexpr Format all[] = {Format::srt, Format::vtt, Format::ass, Format::sbv, Format::ttml, Format::lrc, Format::microdvd};
unsigned checks = 0, failures = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
// Runs one group; a failure ends the group, not the run.
template <class Group> void Run(const char* name, Group group) {
    try { group(); }
    catch (const std::exception& error) { ++failures; std::fprintf(stderr, "FAILED %s: %s\n", name, error.what()); }
}
registry::Bytes View(std::string_view text) { return std::as_bytes(std::span(text)); }
std::string Text(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
std::string Value(const registry::Report& report, std::string_view name) {
    for (const auto& [key, value] : report) if (key == name) return value;
    return {};
}
// "start-end speaker|text" per cue, cues separated by '#', LF shown as '/'.
std::string Show(const models::SubtitleTrack& track) {
    std::string out;
    for (const auto& cue : track.cues) {
        if (!out.empty()) out += "#";
        out += std::to_string(cue.startMilliseconds) + "-" + std::to_string(cue.endMilliseconds) + " " + cue.speaker + "|" + cue.text;
    }
    std::replace(out.begin(), out.end(), '\n', '/');
    return out;
}
void Reads(Format format, std::string_view source, const std::string& expected, const registry::Report& counts = {}, const st::ReadOptions& options = {}) {
    const auto read = st::Read(format, View(source), options);
    Check(bool(read), "rejected: " + std::string(source.substr(0, 200)) + " -> " + (read ? "" : read.failure->code + ": " + read.failure->message));
    Check(Show(read.track) == expected, "expected " + expected + "\n     got " + Show(read.track));
    for (const auto& [name, value] : counts)
        Check(Value(read.report, name) == value, name + " expected " + value + " got '" + Value(read.report, name) + "' for " + std::string(source.substr(0, 200)));
}
void Rejects(Format format, std::string_view source, std::string_view code, const st::ReadOptions& options = {}, const registry::Limits& limits = {}) {
    const auto read = st::Read(format, View(source), options, limits);
    Check(!read && read.failure->code == code && read.track.cues.empty() && read.report.empty(), "expected " + std::string(code) + " got " + (read ? "success " + Show(read.track) : read.failure->code)
        + " for " + std::string(source.substr(0, 200)));
}
std::string Put(Format format, const models::SubtitleTrack& track, registry::Report* report = nullptr, const st::WriteOptions& options = {}) {
    auto written = st::Write(format, track, options);
    Check(bool(written), "write failed" + (written ? std::string{} : ": " + written.failure->code));
    if (report) *report = written.report;
    return Text(written.bytes);
}

void SubRip() {
    Reads(Format::srt, "1\n00:00:01,000 --> 00:00:02,500\nHello, <b>world</b>.\n\n2\n00:00:03,000 --> 00:00:04,000\nTwo\n\n", "1000-2500 |Hello, <b>world</b>.#3000-4000 |Two", {{"cues", "2"}});
    // BOM, CRLF and CR CR LF, missing indices and blank lines, coordinates, loose stamps.
    Reads(Format::srt, "\xEF\xBB\xBF\r\n00:00:01,5 --> 0:0:2.25 X1:1 X2:2 Y1:3 Y2:4\r\r\nA & <B>b</b> <i>c<u>d</i>e</u>\r\n00: 00: 03, 000 -> 00:00:04\r\nx < y <laughs> <font color=\"red\">z</font>\r\n",
        "1500-2250 |A &amp; <b>b</b> <i>c<u>d</u></i><u>e</u>#3000-4000 |x &lt; y &lt;laughs> z", {{"cue_settings_dropped", "1"}, {"tags_dropped", "1"}});
    Reads(Format::srt, "1\n\n00:00:01,000 --> 00:00:02,000\n\nA\n\nB\n7\n\n\n2\n00:00:03,000 --> 00:00:04,000\n3\n\n3\n00:00:05,000 --> 00:00:06,000\n{\\an8}{\\i1}up{\\i0} {literal}\n",
        "1000-2000 |A//B/7#3000-4000 |3#5000-6000 |<i>up</i> {literal}", {{"text_after_blank_line_kept", "1"}, {"override_tags_dropped", "1"}});
    Reads(Format::srt, "1\n00:00:05,000 --> 00:00:05,000\nzero\n\n2\n00:00:01,000 --> 00:00:00,000\nback\n\n3\n00:00:07,000 --> 00:00:08,000\n\n",
        "1000-1001 |back#5000-5001 |zero", {{"cues_reordered", "1"}, {"end_times_repaired", "2"}, {"empty_cues_dropped", "1"}});
    Reads(Format::srt, "-00:00:01,000 --> 00:00:01,000\na<br/>b\x01\n", "0-1000 |a/b", {{"negative_times_clamped", "1"}, {"control_characters_dropped", "1"}});
    Reads(Format::srt, std::string_view("1\n00:00:01,000 --> 00:00:02,000\ncaf\xE9 \x80\n"), "1000-2000 |caf\xC3\xA9 \xE2\x82\xAC", {{"text_encoding", "windows-1252"}}, {"windows-1252", {}});
    Reads(Format::srt, std::string_view("1\n00:00:01,000 --> 00:00:02,000\n\xCF\xF0\n"), "1000-2000 |\xD0\x9F\xD1\x80", {}, {"windows-1251", {}});
    Rejects(Format::srt, "1\n00:00:01,000 --> 00:00:02,000\ncaf\xE9\n", "invalid_text");
    Rejects(Format::srt, "1\n00:00:01,000 --> 00:00:02,000\ncaf\x81\n", "invalid_text", {"windows-1252", {}});
    Rejects(Format::srt, "1\n00:00:01,000 --> 00:00:02,000\nA\n", "invalid_options", {"koi8", {}});
    Rejects(Format::srt, "\xEF\xBB\xBF" "1\n00:00:01,000 --> 00:00:02,000\nA\n", "invalid_options", {"koi8", {}});
    Rejects(Format::srt, "1\n00:0x:01,000 --> 00:00:02,000\nA\n", "invalid_timestamp");
    Rejects(Format::srt, "1\n999999:00:01,000 --> 999999:00:02,000\nA\n", "time_limit");
    Rejects(Format::srt, "just text\n", "no_cues");
    Rejects(Format::srt, "", "empty_source");
    // UTF-16 and UTF-32, both byte orders.
    const std::string plain = "1\n00:00:01,000 --> 00:00:02,000\nA\xF0\x9F\x98\x80\n";
    const std::u32string wide = U"1\n00:00:01,000 --> 00:00:02,000\nA\U0001F600\n";
    for (const bool big : {false, true}) {
        std::string two = big ? "\xFE\xFF" : "\xFF\xFE", four = big ? std::string("\0\0\xFE\xFF", 4) : std::string("\xFF\xFE\0\0", 4);
        const auto unit = [&](std::string& out, std::uint32_t c, int n) { for (int k = 0; k < n; ++k) out.push_back(static_cast<char>(c >> (8 * (big ? n - 1 - k : k)))); };
        for (const auto c : wide) {
            unit(four, c, 4);
            if (c < 0x10000) unit(two, c, 2);
            else { unit(two, 0xD800 + ((c - 0x10000) >> 10), 2); unit(two, 0xDC00 + ((c - 0x10000) & 0x3FF), 2); }
        }
        const auto expected = Show(st::Read(Format::srt, View(plain)).track);
        Reads(Format::srt, two, expected); Reads(Format::srt, two.substr(2), expected); Reads(Format::srt, four, expected);
        Rejects(Format::srt, std::string_view(two).substr(0, two.size() - 1), "truncated");
    }
}
void WebVtt() {
    Reads(Format::vtt, "WEBVTT - title\nKind: captions\nLanguage: en-GB\n\nNOTE a\nb\n\nSTYLE\n::cue { color: red }\n\nREGION\nid:x\n\nintro\n01:02.003 --> 00:01:03.000 line:0 align:start\n"
        "<v.loud Ann &amp; Bo>Hi <c.red>there</c></v> &lt;b&gt; &nbsp;&#x41;&bogus; 1 < 2\n<00:01:02.500><b.x>bold</b>\n\n00:02:00.000 --> 00:02:01.000\n<v Cy>one</v> <v Di>two\n",
        "62003-63000 Ann & Bo|Hi there &lt;b> \xC2\xA0" "A&amp;bogus; 1 &lt; 2/<b>bold</b>#120000-121000 Cy|one two",
        {{"notes_dropped", "1"}, {"style_blocks_dropped", "1"}, {"regions_dropped", "1"}, {"cue_identifiers_dropped", "1"}, {"cue_settings_dropped", "1"},
         {"karaoke_tags_dropped", "1"}, {"tags_dropped", "1"}, {"extra_speakers_dropped", "1"}, {"stray_markup_kept", "1"}});
    Check(st::Read(Format::vtt, View("WEBVTT\nLanguage: en-GB\n\n00:01.000 --> 00:02.000\nx")).track.language == "en-GB", "language header ignored");
    Reads(Format::vtt, "WEBVTT\n\n00:01.000 --> 00:02.000\nx\n00:02.000 --> 00:03.000\ny\n\nlost\ntext\n", "1000-2000 |x#2000-3000 |y", {{"stray_lines_dropped", "2"}});
    Rejects(Format::vtt, "00:01.000 --> 00:02.000\nx", "missing_header");
    Rejects(Format::vtt, "WEBVTTX\n\n00:01.000 --> 00:02.000\nx", "missing_header");
    Rejects(Format::vtt, "WEBVTT\n\n00:01.000 --> soon\nx", "invalid_timestamp");
    Rejects(Format::vtt, "WEBVTT\n", "no_cues");
}
void SubStation() {
    const std::string head = "[Script Info]\nTitle: T\nScriptType: v4.00+\nLanguage: fr\n\n[V4+ Styles]\n"
        "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut\n"
        "Style: Default,Arial,20,0,0,0,0,0,0,0,0\nStyle: Slant,Arial,20,0,0,0,0,-1,-1,0,0\n\n[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n";
    const auto line = [&](const std::string& text, const std::string& style = "Default") { return head + "Dialogue: 0,0:00:01.05,1:00:02.50," + style + ",Ann,0,0,0,," + text + "\n"; };
    const auto is = [&](const std::string& text, const std::string& expected, const registry::Report& counts = {}, const std::string& style = "Default") {
        Reads(Format::ass, line(text, style), "1050-3602500 Ann|" + expected, counts);
    };
    is("a, b\\Nc\\nd\\he", "a, b/c/d\xC2\xA0" "e", {{"title", "T"}, {"styles_dropped", "2"}});
    is("{\\b1}b{\\b0} {\\i1}i{\\i} {\\u1\\b700}bu{\\r}n{\\b400}m", "<b>b</b> <i>i</i> <b><u>bu</u></b>nm");
    is("{\\pos(1,2)\\bord2\\blur3\\be1\\iclip(1,2,3,4)\\t(0,1,\\b1\\i1)\\an8\\fs20\\1c&HFF&}x{\\k20}y{\\kf5}z", "xyz", {{"override_tags_dropped", "9"}, {"karaoke_tags_dropped", "2"}});
    is("{\\p1}m 0 0 l 10 10{\\p0}seen{\\pbo4}", "seen", {{"drawings_dropped", "1"}, {"override_tags_dropped", "1"}});
    is("a{a comment}b {open", "ab {open", {{"inline_comments_dropped", "1"}});
    is("\\{x\\} <b> & \\q", "{x} &lt;b> &amp; \\q");
    is("s{\\i0}t{\\rDefault}u{\\r}v", "<b><i>s</i>t</b>u<b><i>v</i></b>", {{"style_formatted_cues", "1"}}, "Slant");
    is("x", "<b><i>x</i></b>", {}, "*Slant");
    Check(st::Read(Format::ass, View(line("x"))).track.language == "fr", "script language ignored");
    Reads(Format::ass, head + "Comment: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,no\nPicture: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,a.png\nDialogue: 2,0:00:03.00,0:00:04.00,Default,,5,0,0,Banner;1,yes\n\n[Fonts]\nfontname: a.ttf\n[!\"#$\n",
        "3000-4000 |yes", {{"comment_events_dropped", "1"}, {"media_events_dropped", "1"}, {"layers_dropped", "1"}, {"cue_margins_dropped", "1"}, {"effects_dropped", "1"}, {"embedded_files_dropped", "1"}});
    Reads(Format::ass, "[Events]\nDialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,bare\n", "1000-2000 |bare");
    Reads(Format::ass, "[script info]\nScriptType: v4.00\n[V4 Styles]\nStyle: Default,Arial,20,1,2,3,4,-1,0,1\n[Events]\nDialogue: Marked=0,0:00:01.00,0:00:02.00,Default,,0,0,0,,ssa\n", "1000-2000 |<b>ssa</b>");
    Rejects(Format::ass, line("{\\p1}m 0 0"), "no_cues");
    Rejects(Format::ass, "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,x\n", "missing_header");
    Rejects(Format::ass, head + "Dialogue: 0,0:00:01.00,0:00\n", "truncated");
    Rejects(Format::ass, head + "Dialogue: 0,0:00:01.00,later,Default,,0,0,0,,x\n", "invalid_timestamp");
    Rejects(Format::ass, "[Events]\nFormat: Start, Text, End\n", "invalid_format_line");
}
void Others() {
    Reads(Format::sbv, "0:00:00.599,0:00:04.160\n>> ALICE: Hi[br]there\n\n0:00:05.000,0:00:06.000\n<b>a</b>\nb", "599-4160 |>> ALICE: Hi/there#5000-6000 |&lt;b>a&lt;/b>/b");
    Rejects(Format::sbv, "0:00:13.f89,0:00:15.489\nx", "invalid_timestamp");
    Reads(Format::sbv, "0:00:01.000,0:00:02.000\n10:20:30, then: more\n", "1000-2000 |10:20:30, then: more");
    Rejects(Format::sbv, "x", "no_cues");

    Reads(Format::lrc, "[ti:T]\n[la:en]\n[offset:+500]\n[00:01.00]a\n[00:03.5][00:09]again\n[1:01:50]c <b>\n[00:06.00]<00:06.00> w <00:06.50> v\n[00:07.00]\nplain\n[01:00:02.5]h\n",
        "500-3000 |a#3000-5500 |again#5500-6500 |w v#8500-61000 |again#61000-3602000 |c &lt;b>#3602000-3607000 |h",
        {{"lrc_ti", "T"}, {"offset_ms_applied", "500"}, {"repeated_lines_expanded", "1"}, {"word_times_dropped", "2"}, {"clear_lines_applied", "1"}, {"untimed_lines_dropped", "1"}, {"end_times_derived", "5"}});
    Rejects(Format::lrc, "[ti:T]\nwords\n", "no_cues");
    Rejects(Format::lrc, "[00:0x.00]words\n", "invalid_timestamp");

    Reads(Format::microdvd, "{1}{1}25\n{25}{50}a|{y:i}b{c:$ff}\n{75}{}{Y:b,u}c|d\n{100}{125}/slash/|e {x\n",
        "1000-2000 |a/<i>b</i>#3000-4000 |<b><u>c/d</u></b>#4000-5000 |<i>slash</i>/e {x",
        {{"fps", "25"}, {"fps_source", "declared"}, {"format_codes_dropped", "1"}, {"slash_italics_applied", "1"}, {"end_times_derived", "1"}});
    Reads(Format::microdvd, "{23976}{47952}a", "1000000-2000000 |a", {{"fps_source", "default"}});
    Reads(Format::microdvd, "{24000}{48000}a", "1001000-2002000 |a", {{"fps_source", "option"}}, {"auto", "24000/1001"});
    Reads(Format::microdvd, "[10][25]a|/b\n[30][]c\n", "1000-2500 |a/<i>b</i>#3000-8000 |c", {{"variant", "mpl2"}});
    Reads(Format::microdvd, "[INFORMATION]\n[TITLE]x\n[END INFORMATION]\n[SUBTITLE]\n00:00:01.00,00:00:02.50\na[br]b|c\n\n00:00:03.00,00:00:04.00\nd\n", "1000-2500 |a/b/c#3000-4000 |d", {{"variant", "subviewer2"}});
    Reads(Format::microdvd, "[TITLE]\nx\n[START SCRIPT]\n[00:00:01]\na|b\n[00:00:03]\n\n[00:00:04]\nc\n[00:00:05]\n[end]\n", "1000-3000 |a/b#4000-5000 |c", {{"variant", "subviewer1"}});
    Rejects(Format::microdvd, std::string_view("\0\0\1\xBA rest", 9), "unsupported_variant");
    Rejects(Format::microdvd, "hello\n", "missing_header");
    Rejects(Format::microdvd, "{1}{2}a\n{3}{x}b\n", "invalid_timestamp");
    for (const char* fps : {"0", "x", "25/0", "1001", "0.5", "-25", "25.", "99999999"}) {
        Rejects(Format::microdvd, "{1}{2}a", "invalid_options", {"auto", fps});
        Rejects(Format::microdvd, "[1][2]a", "invalid_options", {"auto", fps}); // no frames, still a malformed option
    }
}
std::string Tt(const std::string& attributes, const std::string& body, const std::string& head = {}) {
    return "<?xml version='1.0'?><tt xmlns='http://www.w3.org/ns/ttml' xmlns:tts='http://www.w3.org/ns/ttml#styling' xmlns:ttp='http://www.w3.org/ns/ttml#parameter' xmlns:ttm='http://www.w3.org/ns/ttml#metadata' "
        + attributes + "><head>" + head + "</head><body>" + body + "</body></tt>";
}
void TimedText() {
    const auto time = [](const std::string& expression, std::int64_t expected, const std::string& attributes = {}) {
        Reads(Format::ttml, Tt(attributes, "<div><p begin='" + expression + "' dur='1h'>x</p></div>"), std::to_string(expected) + "-" + std::to_string(expected + 3'600'000) + " |x");
    };
    time("00:00:01", 1000); time("01:02:03.4567", 3723457); time("100:00:00.1", 360000100); time("00:00:01:15", 1500);
    time("1.5h", 5400000); time("1.5m", 90000); time("1.2345s", 1235); time("1500ms", 1500); time("45f", 1500); time("7.5f", 250); time("3t", 3000);
    time("00:00:01:12", 1501, "ttp:frameRate='24' ttp:frameRateMultiplier='1000 1001'");
    time("48f", 2002, "ttp:frameRate='24' ttp:frameRateMultiplier='1000 1001'");
    time("48f", 2002, "ttp:frameRate='24' ttp:frameRateMultiplier='1000:1001'");
    time("00:00:01:05.1", 1220, "ttp:frameRate='25' ttp:subFrameRate='2'");
    time("30000000t", 3000, "ttp:tickRate='10000000'"); time("50t", 2000, "ttp:frameRate='25'");
    time("00:10:00;00", 600000 - 600, "ttp:timeBase='smpte' ttp:dropMode='dropNTSC' ttp:frameRate='30' ttp:frameRateMultiplier='1001 1001'");
    time("01:00:00:00", 3603600, "ttp:timeBase='smpte' ttp:frameRate='30' ttp:frameRateMultiplier='1000 1001'");
    time("12.5", 12500); time("1:02.5", 62500); time("00:00:01,250", 1250); time("1,5s", 1500);
    for (const char* bad : {"1", "1x", "00:61:00", "s", "1.s", "00:00:01.", "00:00:00:", "-1s", "wallclock(1:00)", "99999999999999h", "9999999999999999s"})
        Rejects(Format::ttml, Tt("", std::string("<div><p begin='") + bad + "' dur='1s'>x</p></div>"), "invalid_timestamp");

    // Nested par and seq containers, clipping, end against dur, timed spans.
    Reads(Format::ttml, Tt("", "<div begin='10s' end='20s'><p begin='1s' end='3s'>a</p><p begin='5s'>b</p><p begin='8s' dur='9s'>c</p><p begin='12s'>never</p></div>"),
        "11000-13000 |a#15000-20000 |b#18000-20000 |c", {{"inactive_text_dropped", "1"}});
    Reads(Format::ttml, Tt("", "<div begin='10s' timeContainer='seq'><p dur='1s'>a</p><p begin='1s' dur='2s' end='2.5s'>b</p><p begin='0.5s'>c</p><p>unreached</p></div>"),
        "10000-11000 |a#12000-13500 |b#14000-19000 |c", {{"end_times_derived", "1"}, {"inactive_text_dropped", "1"}});
    Reads(Format::ttml, Tt("", "<div timeContainer='seq'><div><p dur='2s'>a</p><p dur='3s'>b</p></div><p dur='1s'>c</p></div>"), "0-2000 |a#0-3000 |b#3000-4000 |c");
    Reads(Format::ttml, Tt("", "<div><p begin='1s' end='5s'>One <span begin='1s'>two </span><span begin='2s' end='3s'>three</span></p></div>"),
        "1000-2000 |One#2000-3000 |One two#3000-4000 |One two three#4000-5000 |One two", {{"timed_span_paragraphs_split", "1"}});
    // An open end lasts to the end of the document when the file states ends; regions have their own times.
    Reads(Format::ttml, Tt("", "<div><p>title</p><p begin='1s' end='2s'>a</p><p begin='7s' end='9s'>b</p></div>"), "0-12000 |title#1000-2000 |a#7000-9000 |b", {{"end_times_derived", "1"}});
    Reads(Format::ttml, Tt("", "<div><p begin='1s'>a</p><p begin='3s'>b</p></div>"), "1000-3000 |a#3000-8000 |b");
    Reads(Format::ttml, Tt("", "<div region='r'><p begin='1s' end='9s'>a <span begin='1s'>b</span></p><p end='3s'>c</p></div>", "<layout><region xml:id='r' begin='4s' end='5s'/></layout>"), "4000-5000 |a b", {{"inactive_text_dropped", "1"}});
    // White space, breaks, styles by attribute, reference, region and inheritance.
    Reads(Format::ttml, Tt("", "<div><p begin='0s' end='1s'>\n   a \n  b <br/>\n  c<span xml:space='preserve'>  d </span></p></div>"), "0-1000 |a b/c  d");
    const std::string styles = "<styling><style xml:id='b' tts:fontWeight='bold'/><style xml:id='bi' style='b' tts:fontStyle='italic' tts:color='red'/><style xml:id='loop' style='loop2'/><style xml:id='loop2' style='loop'/></styling>"
        "<layout><region xml:id='r'><style tts:textDecoration='underline'/></region></layout>";
    Reads(Format::ttml, Tt("", "<div style='bi'><p begin='0s' end='1s'>a<span tts:fontWeight='normal'>b</span></p><p begin='1s' end='2s' region='r' style='loop'>c<span tts:textDecoration='noUnderline' tts:fontStyle='normal' tts:color='x'>d</span></p></div>", styles),
        "0-1000 |<b><i>a</i></b><i>b</i>#1000-2000 |<b><i><u>c</u></i>d</b>", {{"styles_dropped", "4"}, {"regions_dropped", "1"}, {"region_references_dropped", "1"}, {"style_attributes_dropped", "1"}});
    Reads(Format::ttml, Tt("xml:lang='en'", "<div><p begin='0s' end='1s' ttm:agent='a'>&lt;x&#x26;<![CDATA[<y>]]><!-- no --><metadata><ttm:desc>no</ttm:desc></metadata><set tts:color='red'/></p><p begin='1s' end='2s' tts:display='none'>hidden</p><p begin='1s' end='5s' tts:display='none'><set begin='1s' dur='1s' tts:display='auto'/>flash</p></div>",
        "<metadata><ttm:agent xml:id='a' type='person'><ttm:name type='full'> Ann </ttm:name></ttm:agent></metadata>"),
        "0-1000 Ann|&lt;x&amp;&lt;y>#2000-3000 |flash", {{"animations_dropped", "2"}, {"hidden_elements_dropped", "1"}, {"animated_display_applied", "1"}});
    Reads(Format::ttml, "<tt:tt xmlns:tt='http://www.w3.org/2006/10/ttaf1' xmlns:s='http://www.w3.org/2006/10/ttaf1#style'><tt:body><tt:div><tt:p begin='1s' end='2s' s:fontStyle='italic'>x</tt:p></tt:div></tt:body></tt:tt>", "1000-2000 |<i>x</i>");
    Reads(Format::ttml, "<tt><body><p begin='1s' end='2s'>x</p></body></tt>", "1000-2000 |x", {{"missing_namespace", "1"}});
    Reads(Format::ttml, "<?xml version='1.0' encoding='ISO-8859-1'?><tt xmlns='http://www.w3.org/ns/ttml'><body><div><p begin='1s' end='2s'>\xE9</p></div></body></tt>", "1000-2000 |\xC3\xA9", {{"text_encoding", "iso-8859-1"}});
    Reads(Format::ttml, "<tt xmlns='http://www.w3.org/ns/ttml' xmlns:i='http://music.apple.com/lyric-ttml-internal' i:timing='Word'><body><div begin='9.5' end='12'><p begin='10.5' end='11.5'><span begin='10.5' end='11'>One</span> <span begin='11' end='11.5'>two</span></p></div></body></tt>",
        "10500-11500 |One two", {{"word_times_dropped", "2"}, {"time_reference", "absolute"}});
    Rejects(Format::ttml, Tt("xmlns:smpte='http://www.smpte-ra.org/schemas/2052-1/2010/smpte-tt'", "<div begin='1s' end='2s' smpte:backgroundImage='#i'/>"), "unsupported_variant");
    Rejects(Format::ttml, "<html/>", "missing_header");
    Rejects(Format::ttml, Tt("", ""), "no_cues");
    Rejects(Format::ttml, "<!DOCTYPE tt [<!ENTITY a 'b'>]><tt/>", "unsupported_variant");
    Rejects(Format::ttml, "<?xml version='1.0' encoding='shift_jis'?><tt/>", "unsupported_encoding");
    for (const char* bad : {"<tt><a></b></tt>", "<tt a='1' a='2'/>", "<tt>&nbsp;</tt>", "<tt/><tt/>", "<tt a=1/>", "<tt>&#0;</tt>", "x<tt/>", "<tt a='<'/>", "<tt><!ELEMENT a></tt>"})
        Rejects(Format::ttml, bad, "invalid_xml");
    Rejects(Format::ttml, "<tt><body>", "truncated");
    Rejects(Format::ttml, Tt("ttp:frameRate='0'", ""), "invalid_parameter");
    Rejects(Format::ttml, Tt("ttp:frameRateMultiplier='1 x'", ""), "invalid_parameter");
    Rejects(Format::ttml, Tt("ttp:timeBase='sun'", ""), "invalid_parameter");
    std::string deep, close;
    for (int i = 0; i < 61; ++i) { deep += "<div>"; close += "</div>"; }
    Reads(Format::ttml, Tt("", deep + "<p end='1s'>x</p>" + close), "0-1000 |x"); // tt, body, 61 div, p: 64 levels
    Rejects(Format::ttml, Tt("", "<div>" + deep + "<p end='1s'>x</p>" + close + "</div>"), "depth_limit");
    // Quadratic timing divisions stop at a budget instead of running for minutes.
    std::string many;
    for (int i = 0; i < 6000; ++i) many += "<span begin='" + std::to_string(i) + "ms' end='" + std::to_string(20000 + i) + "ms'>x</span>";
    Rejects(Format::ttml, Tt("", "<div><p>" + many + "</p></div>"), "complexity_limit");
}

models::SubtitleTrack Track() {
    models::SubtitleTrack track;
    track.language = "pt-BR";
    track.cues = {{1000, 2500, "Hello, <b>bold <i>both</i></b> &amp; &lt;b>\nsecond\t<u>line</u>", "Ann \"A\" <&>"},
        {2000, 3000, "<i>all\nslanted</i>", ""},
        {3600000, 3601230, "{\\an8} \\N {y:i} | [br] [00:01.00] --> 0:00:01.000,0:00:02.000", "Bob"},
        {3700000, 3701000, "/slash  two\n\n 0:00:01.000,0:00:02.000\n00:00:01,000 --> 00:00:02,000", ""}};
    return track;
}
void Writers() {
    const auto track = Track();
    // The formats that hold the model return it exactly, times included.
    registry::Report report;
    auto back = st::Read(Format::ttml, View(Put(Format::ttml, track, &report)));
    Check(bool(back) && Show(back.track) == Show(track) && back.track.language == "pt-BR" && report.empty(), "TTML changed the track:\n" + Show(track) + "\n" + Show(back.track));
    back = st::Read(Format::ass, View(Put(Format::ass, track, &report)));
    Check(bool(back) && Show(back.track) == Show(track) && back.track.language == "pt-BR", "ASS changed the track:\n" + Show(track) + "\n" + Show(back.track));
    auto lines = track;
    lines.cues[3].text.erase(lines.cues[3].text.find("\n\n"), 1);
    back = st::Read(Format::vtt, View(Put(Format::vtt, track, &report)));
    Check(bool(back) && Show(back.track) == Show(lines), "WebVTT changed the track:\n" + Show(lines) + "\n" + Show(back.track));
    Check(Value(report, "blank_lines_dropped") == "1" && Value(report, "language_dropped") == "pt-BR" && Value(report, "lossy_output") == "true", "WebVTT losses not reported");
    for (auto& cue : lines.cues) cue.speaker.clear();
    back = st::Read(Format::srt, View(Put(Format::srt, track, &report)));
    Check(bool(back) && Show(back.track) == Show(lines), "SubRip changed the track:\n" + Show(lines) + "\n" + Show(back.track));
    Check(Value(report, "speakers_dropped") == "2", "SubRip losses not reported");
    auto plain = lines;
    for (auto& cue : plain.cues)
        for (const std::string tag : {"<b>", "</b>", "<i>", "</i>", "<u>", "</u>"})
            for (std::size_t at; (at = cue.text.find(tag)) != std::string::npos;) cue.text.erase(at, tag.size());
    back = st::Read(Format::sbv, View(Put(Format::sbv, track, &report)));
    Check(bool(back) && Show(back.track) == Show(plain), "SBV changed the track:\n" + Show(plain) + "\n" + Show(back.track));
    Check(Value(report, "formatted_cues_flattened") == "2", "SBV losses not reported");
    const auto dvd = Put(Format::microdvd, track, &report, {"25"});
    Check(dvd.starts_with("{1}{1}25\n{25}{63}Hello, bold both") && dvd.find("{50}{75}{Y:i}all|slanted\n") != std::string::npos, "MicroDVD output: " + dvd);
    Check(Value(report, "partial_line_styles_dropped") == "1" && Value(report, "times_rounded") == "2" && Value(report, "characters_replaced") == "1", "MicroDVD losses not reported");
    back = st::Read(Format::microdvd, View(dvd));
    Check(bool(back) && back.track.cues[3].text == plain.cues[3].text && back.track.cues[2].startMilliseconds == 3600000, "MicroDVD changed the track: " + Show(back.track));
    const auto lrc = Put(Format::lrc, track, &report);
    Check(lrc.starts_with("[la:pt-BR]\n[00:01.00]Hello, bold both & <b>\n[00:01.00]second\tline\n[00:02.00]all\n[00:02.00]slanted\n[00:03.00]\n[60:00.00]"), "LRC output: " + lrc);
    Check(Value(report, "line_breaks_split") == "4" && Value(report, "overlapping_ends_dropped") == "1", "LRC losses not reported");
    back = st::Read(Format::lrc, View(lrc));
    Check(bool(back) && back.track.cues[4].endMilliseconds == 3601230 && back.track.cues[4].text == plain.cues[2].text, "LRC changed the track: " + Show(back.track));

    // Every writer is deterministic, and writing what was read back changes nothing more.
    for (const auto format : all) {
        const auto once = Put(format, track);
        Check(once == Put(format, track), "writer is not deterministic");
        const auto again = st::Read(format, View(once));
        Check(bool(again), "own output rejected: " + once);
        Check(Put(format, again.track) == once || format == Format::microdvd, "second generation differs:\n" + once + "\n" + Put(format, again.track));
    }
    // Models that break the rules.
    const auto bad = [](models::SubtitleCue cue) {
        models::SubtitleTrack one;
        one.cues = {{0, 1, "x", ""}, std::move(cue)};
        for (const auto format : all) {
            const auto written = st::Write(format, one);
            Check(!written && written.failure->code == "invalid_model" && written.bytes.empty(), "broken model accepted");
        }
    };
    for (const char* text : {"a < b", "a & b", "<b>x", "</b>", "<b><i>x</b></i>", "<b><b>x</b></b>", "<font>x</font>", "&gt;", "<", "&"}) bad({5, 6, text, ""});
    bad({5, 5, "x", ""}); bad({-5, 5, "x", ""}); bad({5, INT64_MAX, "x", ""}); bad({5, 6, "x", "a\nb"});
    Check(st::Write(Format::srt, {}).failure->code == "no_cues", "empty track written");
    registry::Limits limits;
    const auto size = Put(Format::srt, track).size();
    limits.maximumOutputBytes = size;
    Check(bool(st::Write(Format::srt, track, {}, limits)), "output at the limit rejected");
    limits.maximumOutputBytes = size - 1;
    Check(st::Write(Format::srt, track, {}, limits).failure->code == "output_limit", "output limit ignored");
    limits = {}; limits.maximumItems = 3;
    Check(st::Write(Format::srt, track, {}, limits).failure->code == "item_limit", "cue limit ignored by the writer");
    Check(st::Write(Format::microdvd, track, {"0"}).failure->code == "invalid_options", "zero frame rate accepted");
}
void Limits() {
    for (const auto format : all) {
        const auto source = Put(format, Track());
        const auto cues = st::Read(format, View(source)).track.cues.size();
        registry::Limits limits;
        limits.maximumSourceBytes = source.size();
        Check(bool(st::Read(format, View(source), {}, limits)), "source at the limit rejected");
        limits.maximumSourceBytes = source.size() - 1;
        Rejects(format, source, "source_limit", {}, limits);
        limits = {};
        if (format != Format::ttml) { // TTML counts XML nodes against the same limit
            limits.maximumItems = cues;
            Check(bool(st::Read(format, View(source), {}, limits)), "cues at the limit rejected");
            limits.maximumItems = cues - 1;
            Rejects(format, source, "item_limit", {}, limits);
        } else { limits.maximumItems = 5; Rejects(format, source, "item_limit", {}, limits); }
        limits = {}; limits.maximumModelBytes = 100;
        Rejects(format, source, "model_limit", {}, limits);
    }
    const std::string stamp = "1\n00:00:01,000 --> 00:00:02,000\n";
    Check(bool(st::Read(Format::srt, View(stamp + std::string(st::maximumCueBytes, 'x')))), "cue text at the limit rejected");
    Rejects(Format::srt, stamp + std::string(st::maximumCueBytes + 1, 'x'), "cue_limit");
    // One long line under thousands of tags would expand quadratically; the model budget stops it.
    std::string tags;
    for (int i = 0; i < 9999; ++i) tags += "[00:01.00]";
    registry::Limits limits; limits.maximumModelBytes = 64 * 1024 * 1024;
    Rejects(Format::lrc, tags + std::string(100'000, 'x'), "model_limit", {}, limits);
    Rejects(Format::lrc, tags + "[00:01.00][00:01.00]x", "item_limit");
}
// Inputs that would take quadratic time in a naive reader; the CTest timeout is the check.
void Pathological() {
    const auto repeat = [](std::string_view piece, std::size_t times) { std::string out; for (std::size_t i = 0; i < times; ++i) out += piece; return out; };
    const std::size_t many = 300'000;
    const std::string stamp = "00:00:01.000 --> 00:00:02.000\n";
    for (const char* piece : {"{\\", "<", "<b", "<b>", "&", "{", "</i><i>", "->", "<i>x</i>"}) {
        (void)st::Read(Format::srt, View(stamp + repeat(piece, many)));
        (void)st::Read(Format::vtt, View("WEBVTT\n\n" + stamp + repeat(piece, many)));
        (void)st::Read(Format::microdvd, View("{1}{2}" + repeat(piece, many)));
        (void)st::Read(Format::lrc, View("[00:01.00]" + repeat(piece, many)));
        (void)st::Read(Format::ass, View("[Events]\nDialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,," + repeat(piece, many)));
        Check(!st::Read(Format::ttml, View("<tt>" + repeat(piece, many))), "broken XML accepted");
    }
    std::string styles = "[V4+ Styles]\n";
    for (int i = 0; i < 10'000; ++i) styles += "Style: s" + std::to_string(i) + ",Arial\n";
    Check(bool(st::Read(Format::ass, View(styles + "[Events]\nDialogue: 0,0:00:01.00,0:00:02.00,s1,,0,0,0,," + repeat("{\\rs0}x", many / 10)))), "many styles rejected");
    Rejects(Format::ass, styles + "Style: one more\n", "item_limit");
    (void)st::Read(Format::ass, View("[Script Info]\n" + repeat("Title: x\n", many)));
    (void)st::Read(Format::srt, View(repeat("1\n\n", many) + stamp + "x"));
    (void)st::Read(Format::srt, View(repeat("\n", many) + repeat(stamp, 20'000)));
}
// The model's rules hold for whatever a reader accepts: every writer takes it.
void Accepts(Format format, std::string_view source) {
    registry::Limits limits;
    const auto read = st::Read(format, View(source), {}, limits);
    if (!read) { Check(!read.failure->code.empty() && read.failure->code != "internal_failure" && read.track.cues.empty(), "untyped failure"); return; }
    for (const auto target : all) {
        const auto written = st::Write(target, read.track);
        Check(bool(written), "accepted track not writable: " + (written ? "" : written.failure->code + " ") + Show(read.track).substr(0, 500));
    }
}
void Sweeps() {
    registry::Registry formats;
    arken_fmt_subtitle_register(formats);
    std::vector<std::pair<Format, std::string>> sources;
    const auto known = [](std::string_view id) { return id == "ass" ? Format::ass : id == "sbv" ? Format::sbv : id == "ttml" ? Format::ttml : id == "lrc" ? Format::lrc : Format::microdvd; };
    for (const auto& sample : formats.samples()) sources.emplace_back(known(sample.format), Text(sample.bytes));
    for (const auto format : all) sources.emplace_back(format, Put(format, Track()));
    std::uint32_t seed = 20261;
    const auto random = [&](std::size_t below) { seed = seed * 1664525u + 1013904223u; return static_cast<std::size_t>((seed >> 8) % below); };
    const std::string alphabet = "<>&;:{}[]\\/|,.-0123456789 \n\r\tbiupN'\"=#\xFF\xE2\x80";
    for (const auto& [format, source] : sources) {
        for (std::size_t cut = 0; cut < source.size(); ++cut) {
            Accepts(format, std::string_view(source).substr(0, cut));
            if (format == Format::ttml && cut + 1 < source.size()) Check(!st::Read(format, View(std::string_view(source).substr(0, cut))), "truncated TTML accepted");
        }
        for (int round = 0; round < 3000; ++round) {
            auto mutated = source;
            for (std::size_t n = 1 + random(4); n-- > 0 && !mutated.empty();) {
                const auto at = random(mutated.size());
                switch (random(4)) {
                    case 0: mutated[at] = alphabet[random(alphabet.size())]; break;
                    case 1: mutated.insert(at, 1, alphabet[random(alphabet.size())]); break;
                    case 2: mutated.erase(at, 1 + random(8)); break;
                    default: mutated.insert(random(mutated.size()), mutated.substr(at, 1 + random(24))); break;
                }
            }
            Accepts(format, mutated);
        }
    }
}
void Registry() {
    registry::Registry formats;
    for (const char* id : {"srt", "vtt"}) { // built in elsewhere
        registry::FormatInfo info;
        info.id = info.name = id; info.family = "subtitle"; info.extensions = {id}; info.mediaType = "text/plain";
        formats.addFormat(std::move(info));
        registry::Sample sample;
        sample.format = id; sample.name = "x";
        const std::string text = std::string(id[0] == 'v' ? "WEBVTT\n\n" : "1\n") + "00:00:01.000 --> 00:00:02.500\nHello\n";
        for (const char c : text) sample.bytes.push_back(static_cast<std::byte>(c));
        formats.addSample(std::move(sample));
    }
    arken_fmt_subtitle_register(formats);
    Check(formats.formats().size() == 7 && formats.formatForFileName("A.SSA") == formats.format("ass") && formats.formatForFileName("a.dfxp") == formats.format("ttml")
        && formats.formatForFileName("a.sub") == formats.format("microdvd"), "format lookup failed");
    for (const auto& sample : formats.samples()) {
        unsigned claims = 0;
        for (const auto& info : formats.formats()) {
            if (info.sniff && info.sniff(sample.bytes)) { ++claims; Check(info.id == sample.format, info.id + " claims a sample of " + sample.format); }
            const auto converted = formats.convert(sample.format, info.id, sample.bytes);
            Check(bool(converted) && converted.route == "decode:subtitle:encode" && converted.mediaType == info.mediaType, sample.format + " to " + info.id + " failed");
            Check(converted.bytes == formats.convert(sample.format, info.id, sample.bytes).bytes, "conversion is not deterministic");
            const auto back = formats.convert(info.id, "vtt", converted.bytes);
            Check(bool(back), info.id + " output not readable");
        }
        Check(claims == (sample.format == "srt" || sample.format == "vtt" ? 0u : 1u), "sample of " + sample.format + " not recognised");
    }
    const auto& srt = formats.samples()[0].bytes;
    registry::Options options;
    options.set("shift_ms", "-1500");
    auto shifted = formats.convert("srt", "vtt", srt, options);
    Check(bool(shifted) && Text(shifted.bytes).find("00:00:00.000 --> 00:00:01.000") != std::string::npos && Value(shifted.report, "shifted_starts_clamped") == "1", "shift_ms wrong");
    options.set("shift_ms", "-2500");
    Check(formats.convert("srt", "vtt", srt, options).failure->code == "no_cues", "track shifted away accepted");
    options.set("shift_ms", "1.5");
    Check(formats.convert("srt", "vtt", srt, options).failure->code == "invalid_options", "fractional shift accepted");
    options = {}; options.set("fps", "50");
    auto frames = formats.convert("srt", "microdvd", srt, options);
    Check(bool(frames) && Text(frames.bytes) == "{1}{1}50\n{50}{125}Hello\n", "fps ignored when writing");
    Check(formats.convert("srt", "vtt", srt, options).failure->code == "invalid_options", "fps accepted without MicroDVD");
    const std::string raw = "{50}{100}x";
    Check(Text(formats.convert("microdvd", "sbv", View(raw), options).bytes) == "0:00:01.000,0:00:02.000\nx\n\n", "fps ignored when reading");
    options.set("fps", "");
    Check(formats.convert("microdvd", "sbv", View(raw), options).failure->code == "invalid_options", "empty fps accepted");
    Check(formats.convert("srt", "microdvd", srt, options).failure->code == "invalid_options", "empty fps accepted when writing");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(st::revision).c_str()); return 0; }
    Run("SubRip", SubRip); Run("WebVtt", WebVtt); Run("SubStation", SubStation); Run("Others", Others); Run("TimedText", TimedText);
    Run("Writers", Writers); Run("Limits", Limits); Run("Pathological", Pathological); Run("Registry", Registry); Run("Sweeps", Sweeps);
    if (failures) return 1;
    std::printf("Subtitle format checks passed: %u\n", checks);
    return 0;
}
