#include "arken_fmt_subtitle2_v1/subtitle2.hpp"
#include <bit>
#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>
#include <string>

namespace {
namespace s2 = arken::fmt::subtitle2;
namespace registry = arken::file_conversion::v1::registry;
using s2::Error;
unsigned checks = 0;
void Check(bool ok, const std::string& what) { ++checks; if (!ok) throw std::runtime_error(what); }
s2::Bytes B(std::string_view text) { return {reinterpret_cast<const std::byte*>(text.data()), text.size()}; }
std::string S(const std::vector<std::byte>& bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }
// "start-end:text;" per cue, '|' for line breaks, "speaker>" when present.
std::string Dump(const s2::Track& track) {
    std::string out;
    for (const auto& cue : track.cues) {
        out += std::to_string(cue.startMilliseconds) + "-" + std::to_string(cue.endMilliseconds) + ":";
        if (!cue.speaker.empty()) out += cue.speaker + ">";
        for (const char c : cue.text) out += c == '\n' ? '|' : c;
        out += ";";
    }
    return out;
}
std::string Dump(const s2::DecodeResult& result) { return result ? Dump(result.track) : "!" + std::string(s2::ErrorCode(result.error)); }
void Same(const std::string& got, const std::string& wanted, const std::string& what) { Check(got == wanted, what + ": got " + got + " wanted " + wanted); }
std::string Entry(const s2::Report& report, std::string_view name) {
    for (const auto& [key, value] : report)
        if (key == name) return value;
    return "";
}
s2::Track Cues(std::initializer_list<arken::file_conversion::v1::models::SubtitleCue> cues) { s2::Track t; t.cues = cues; return t; }

// ---- SCC ----
const std::string sccHead = "Scenarist_SCC V1.0\n\n";
std::string Scc(std::string_view body, s2::DecodeOptions options = {}) { return Dump(s2::DecodeScc(B(sccHead + std::string(body)), options)); }
void SccReading() {
    // Frame n of non-drop time code starts at n * 1001 / 30 ms. The flip is the ninth pair.
    Same(Scc("00:00:01:00\t94ae 94ae 9420 9420 9470 9470 c845 4c4c 4f80 942f 942f\n\n00:00:03:00\t942c 942c\n"), "1301-3003:HELLO;", "pop-on");
    Same(Scc("00:10:00;00\t9420 9420 94ae 94ae 9470 9470 c1c2 942f 942f\n00:20:00;00\t942c\n"), "600233-1199999:AB;", "drop-frame");
    Same(Scc("00:00:01:00\t9420 94ae 9470 c1c2 942f\n"), "1134-5134:AB;", "single commands and an open end");
    // Styles: italic preamble, mid-row codes, underline.
    Same(Scc("00:00:00:00\t9420 94ae 94ce c1c2 91a1 4380 9120 c480 942f\n00:00:02:00\t942c\n"), "267-2002:<i>AB</i> <u>C</u> D;", "styles");
    // Two rows out of order, tab offsets, a backspace and delete to end of row.
    Same(Scc("00:00:00:00\t9420 94ae 9470 97a1 c1c2 13d0 4358 94a1 942f\n00:00:02:00\t942c\n"), "267-2002:C|AB;", "rows and backspace");
    Same(Scc("00:00:00:00\t9420 94ae 9470 c1c2 4344 94d0 9470 97a2 94a4 942f\n00:00:02:00\t942c\n"), "300-2002:AB;", "delete to end of row");
    // Special and extended characters (the latter replace the character before them).
    Same(Scc("00:00:00:00\t9420 94ae 9470 9137 9137 c180 9220 9220 2a5c 942f\n00:00:02:00\t942c\n"), "300-2002:\xe2\x99\xaa\xc3\x81\xc3\xa1\xc3\xa9;", "character sets");
    // Roll-up: one cue per row; the last row ends at the erase.
    Same(Scc("00:00:01:00\t9425 9425 94ad 94ad 9470 9470 c1c2\n00:00:02:00\t94ad 94ad 9470 9470 4344\n00:00:03:00\t942c 942c\n"),
        "1201-2135:AB;2135-3003:CD;", "roll-up");
    // Paint-on: the second pass adds a row to what is on the screen.
    Same(Scc("00:00:01:00\t9429 9429 94d0 94d0 c1c2\n00:00:02:00\t9429 9429 9470 9470 4344\n00:00:03:00\t942c\n"), "1134-2135:AB;2135-3003:AB|CD;", "paint-on");
    // Channels.
    const std::string two = "00:00:00:00\t9420 94ae 9470 c1c2 1c20 1cae 1c70 4344 942f 1c2f\n00:00:02:00\t942c 1c2c\n";
    Same(Scc(two), "267-2002:AB;", "channel 1");
    s2::DecodeOptions other; other.channel = 2;
    Same(Scc(two, other), "300-2035:CD;", "channel 2");
    s2::DecodeOptions shift; shift.shiftMilliseconds = -1000;
    Same(Scc("00:00:00:00\t9420 9470 c1c2 942f\n00:00:02:00\t942c\n", shift), "0-1002:AB;", "shift clips");
    shift.shiftMilliseconds = -5000;
    Same(Scc("00:00:00:00\t9420 9470 c1c2 942f\n00:00:02:00\t942c\n", shift), "!no_cues", "shift drops everything");
    // Text mode is counted, never shown.
    const auto text = s2::DecodeScc(B(sccHead + "00:00:00:00\t942a 942a c1c2 9420 9470 c1c2 942f\n"));
    Check(text && Entry(text.report, "text_mode_characters_dropped") == "2", "text mode not counted");
    // Text mode in the middle of a roll-up row neither moves its cursor nor clears it.
    const auto resumed = s2::DecodeScc(B(sccHead + "00:00:01:00\t9425 9425 94ad 94ad 9470 9470 c1c2\n00:00:02:00\t942a 942a 9440 9440 94ad 94ad c1c2 9137\n00:00:02:15\t9425 9425 4344\n00:00:04:00\t942c 942c\n"));
    Same(Dump(resumed), "1201-4004:ABCD;", "text mode inside a roll-up row");
    Check(Entry(resumed.report, "text_mode_characters_dropped") == "3" && Entry(resumed.report, "characters_overwritten").empty(), "resumed row report");
    // Leaving roll-up for pop-on and coming back closes the open row instead of overwriting it.
    Same(Scc("00:00:01:00\t9425 9425 94ad 94ad 9470 9470 c1c2 c1c2\n00:00:02:00\t9420 9420\n00:00:03:00\t9425 9425 9470 9470 4344\n00:00:04:00\t942c 942c\n"),
        "1201-3003:ABAB;3136-4004:CD;", "roll-up after pop-on mode");
    // A doubled command split over two adjoining lines is still one command; after a gap it is a new one.
    Same(Scc("00:00:01:00\t9420 9420 94ae 94ae 9470 9470 c1c2 942f\n00:00:01:08\t942f\n00:00:03:00\t942c 942c\n"), "1235-3003:AB;", "command doubled across lines");
    // A caption that is loaded but never shown is counted, also after others were shown.
    const auto unseen = s2::DecodeScc(B(sccHead + "00:00:01:00\t9420 94ae 9470 c1c2 942f\n00:00:03:00\t942c\n00:00:04:00\t9420 94ae 9470 4344\n"));
    Check(unseen && unseen.track.cues.size() == 1 && Entry(unseen.report, "captions_never_displayed") == "1", "unseen caption");
    Same(Scc("00:00:01:00\t9420 9470 c1c2 942f\r\n\r\n00:00:02:00\t942c\r\n"), "1101-2002:AB;", "CRLF");
    Same(Scc("00:00:01:00\t9420 9470 c1c2 942f\n00:00:02:00\t942c\nx"), "!truncated", "stray tail");
    Same(Scc("00:00:01:30\t9420\n"), "!invalid_timecode", "frame 30");
    Same(Scc("00:00:02:00\t9420\n00:00:01:00\t942c\n"), "!invalid_timecode", "decreasing time");
    Same(Scc("00:00:01:00\t9420 94zz 942c\n"), "!invalid_syntax", "bad hex");
    Same(Scc("00:00:01:00\t9420 942"), "!truncated", "cut group");
    Same(Scc("00:00:01:00\t942c\n"), "!no_cues", "no captions");
    Check(s2::DecodeScc(B("Scenarist_SCC V2.0\n")).error == Error::unsupported_variant, "other version");
    Check(s2::DecodeScc(B("Hello")).error == Error::wrong_magic, "wrong magic");
    other.channel = 3;
    Check(s2::DecodeScc(B(sccHead), other).error == Error::invalid_options, "channel 3");
}
void SccWriting() {
    const auto one = s2::EncodeScc(Cues({{2000, 4000, "Hello <i>big</i> world", ""}}));
    Check(bool(one), "scc encode");
    // 15 columns wide: column 8 is the fourth indent; 18 pairs load in the 18 frames before the flip.
    Same(S(one.bytes), sccHead + "00:00:01;12\t94ae 94ae 9420 9420 94f4 94f4 c8e5 ecec ef80 91ae 91ae 62e9 6780 9120 9120 f7ef f2ec 6480\n\n"
        "00:00:02;00\t942f 942f\n\n00:00:04;00\t942c 942c\n", "scc text");
    Same(Dump(s2::DecodeScc(one.bytes)), "2002-4004:Hello <i>big</i> world;", "scc self");
    s2::EncodeOptions whole; whole.dropFrame = false;
    Check(S(s2::EncodeScc(Cues({{2000, 4000, "A", ""}}), whole).bytes).find("00:00:02:00\t942f") != std::string::npos, "non-drop");
    // Every representable character survives, with odd parity throughout.
    const std::string set = " !\"#$%&()+,-./0123456789:;=>?@AMZ[]amz\xc3\xa1\xc3\xa9\xc3\xad\xc3\xb3\xc3\xba\xc3\xa7\xc3\xb7\xc3\x91\xc3\xb1\xe2\x96\x88"
        "\xc2\xae\xc2\xb0\xc2\xbd\xc2\xbf\xe2\x84\xa2\xc2\xa2\xc2\xa3\xe2\x99\xaa\xc3\xa0\xc3\xa8\xc3\xa2\xc3\xaa\xc3\xae\xc3\xb4\xc3\xbb"
        "\xc3\x81\xc3\x89\xc3\x93\xc3\x9a\xc3\x9c\xc3\xbc\xe2\x80\x98\xc2\xa1*'\xe2\x80\x94\xc2\xa9\xe2\x84\xa0\xe2\x80\xa2\xe2\x80\x9c\xe2\x80\x9d"
        "\xc3\x80\xc3\x82\xc3\x87\xc3\x88\xc3\x8a\xc3\x8b\xc3\xab\xc3\x8e\xc3\x8f\xc3\xaf\xc3\x94\xc3\x99\xc3\xb9\xc3\x9b\xc2\xab\xc2\xbb"
        "\xc3\x83\xc3\xa3\xc3\x8d\xc3\x8c\xc3\xac\xc3\x92\xc3\xb2\xc3\x95\xc3\xb5{}\\^_|~\xc3\x84\xc3\xa4\xc3\x96\xc3\xb6\xc3\x9f\xc2\xa5\xc2\xa4"
        "\xe2\x94\x82\xc3\x85\xc3\xa5\xc3\x98\xc3\xb8\xe2\x94\x8c\xe2\x94\x90\xe2\x94\x94\xe2\x94\x98";
    s2::Track track;
    std::int64_t at = 10000;
    std::string wanted;
    for (std::size_t i = 1; i < set.size();) {
        std::size_t n = 1;
        while (i + n < set.size() && (static_cast<unsigned char>(set[i + n]) & 0xc0) == 0x80) ++n;
        auto c = set.substr(i, n);
        if (c == "&") c = "&amp;";
        track.cues.push_back({at, at + 1500, "x" + c + "y" + c, ""});
        wanted += "x" + c + "y" + c + "\n";
        at += 3000;
        i += n;
    }
    const auto all = s2::EncodeScc(track);
    Check(bool(all), "character sweep");
    std::string got;
    const auto swept = s2::DecodeScc(all.bytes);
    Check(bool(swept) && Entry(swept.report, "parity_errors").empty(), "parity");
    for (std::size_t i = 0; i < swept.track.cues.size(); ++i) {
        got += swept.track.cues[i].text + "\n";
        Check(std::abs(swept.track.cues[i].startMilliseconds - track.cues[i].startMilliseconds) <= 17
            && std::abs(swept.track.cues[i].endMilliseconds - track.cues[i].endMilliseconds) <= 17, "frame rounding");
    }
    Same(got, wanted, "characters");
    // Typed failure, then replacement.
    const auto foreign = Cues({{1000, 2000, "\xe2\x82\xac\xe2\x80\xa6\xc5\x81\xe4\xb8\xad", ""}});
    Check(s2::EncodeScc(foreign).error == Error::unsupported_character && s2::EncodeScc(foreign).cue == 1, "unsupported character");
    s2::EncodeOptions lossy; lossy.lossy = true;
    const auto replaced = s2::EncodeScc(foreign, lossy);
    Check(replaced && Entry(replaced.report, "characters_replaced") == "4", "replacement count");
    Same(Dump(s2::DecodeScc(replaced.bytes)), "1001-2002:EUR...L?;", "replacement text");
    // Wrapping at 32 columns, a long word, and the row limit.
    const auto wrapped = s2::EncodeScc(Cues({{9000, 12000, "The quick brown fox jumps over the lazy dog " + std::string(40, 'w'), ""}}));
    Same(Dump(s2::DecodeScc(wrapped.bytes)), "9009-12012:The quick brown fox jumps over|the lazy dog|" + std::string(32, 'w') + "|" + std::string(8, 'w') + ";", "wrap");
    Same(Dump(s2::DecodeScc(s2::EncodeScc(Cues({{9000, 12000, "<i>" + std::string(32, 'i') + "</i>", ""}})).bytes)), "9009-12012:<i>" + std::string(32, 'i') + "</i>;", "full italic row");
    std::string many = "a";
    for (int i = 0; i < 14; ++i) many += "\na";
    Check(bool(s2::EncodeScc(Cues({{9000, 12000, many, ""}}))), "15 rows");
    Check(s2::EncodeScc(Cues({{9000, 12000, many + "\na", ""}})).error == Error::too_many_rows, "16 rows");
    // A caption that ends while the next one loads, and one without time to load.
    const auto tight = s2::EncodeScc(Cues({{3000, 5000, "First caption", ""}, {5200, 7000, "Second caption with a long row", ""}, {7000, 7100, "Third", ""}, {7100, 9000, "Fourth one", ""}}));
    const auto back = s2::DecodeScc(tight.bytes);
    Same(Dump(back).substr(0, 70), "3003-5005:First caption;5205-7007:Second caption with a long row;7007-", "interleaved erase");
    Check(back.track.cues.size() == 4 && !Entry(tight.report, "captions_delayed").empty() && back.track.cues[3].text == "Fourth one", "late caption");
    // Overlaps merge.
    Same(Dump(s2::DecodeScc(s2::EncodeScc(Cues({{3000, 9000, "A", ""}, {5000, 7000, "B", ""}})).bytes)), "3003-5005:A;5005-7007:A|B;7007-9009:A;", "overlap");
    Check(s2::EncodeScc(Cues({{86399000, 86401000, "A", ""}})).error == Error::invalid_model, "after 24 hours");
    Check(s2::EncodeScc(Cues({{5, 5, "A", ""}})).error == Error::invalid_model, "empty duration");
    Check(s2::EncodeScc(Cues({{5, 9, "\xff", ""}})).error == Error::invalid_model, "bad UTF-8");
    Check(s2::EncodeScc(Cues({{5, 9, " ", ""}})).error == Error::no_cues && s2::EncodeScc({}).error == Error::no_cues, "no text");
    // Drop-frame labels around each boundary, read back by the independent parser rule.
    for (const std::int64_t frame : {1799, 1800, 1801, 3597, 3598, 17981, 17982, 17983, 107891, 107892, 2589407}) {
        const std::int64_t ms = (frame * 1001 + 15) / 30;
        const auto coded = s2::DecodeScc(s2::EncodeScc(Cues({{ms - 2000, ms - 500 > 86399000 ? ms - 400 : ms, "T", ""}})).bytes);
        Check(coded && std::abs(coded.track.cues[0].startMilliseconds - (ms - 2000)) <= 17, "drop-frame label " + std::to_string(frame));
    }
}

// ---- SAMI ----
std::string Sami(std::string_view body, s2::DecodeOptions options = {}) { return Dump(s2::DecodeSami(B("<SAMI><BODY>" + std::string(body) + "</BODY></SAMI>"), options)); }
void SamiFormat() {
    const std::string file = "<sami>\n<head><title>t</title><style type=\"text/css\"><!--\nP { font-size: 10pt }\n.ENCC { Name: English; lang: en-US; }\n.FRCC { lang:fr-FR }\n--></style></head>\n<body>\n"
        "<!-- note --><Sync START=\"1000\"><P Class=ENCC ID=Source>MAN<P Class=ENCC>Hello,<BR/>\n  <FONT color=red>red</FONT> &lt;3 &eacute;&#8212;\n<P Class=FRCC>Bonjour\n"
        "<SYNC Start=2000><P Class=ENCC>&nbsp;\n<SYNC Start=3000ms><P Class=FRCC>&nbsp;<P Class=ENCC><span style=\"font-style: italic\">it</span> <b><u>x</u></b>\n</body></sami>";
    const auto read = s2::DecodeSami(B(file));
    Same(Dump(read), "1000-2000:MAN>Hello,|red &lt;3 \xc3\xa9\xe2\x80\x94;3000-7000:<i>it</i> <b><u>x</u></b>;", "sami");
    Check(read.track.language == "en-US" && Entry(read.report, "other_language_cues_dropped") == "1" && Entry(read.report, "derived_end_times") == "1", "sami report");
    s2::DecodeOptions french; french.language = "fr";
    Same(Dump(s2::DecodeSami(B(file), french)), "1000-3000:Bonjour;", "language tag");
    french.language = "frcc";
    Same(Dump(s2::DecodeSami(B(file), french)), "1000-3000:Bonjour;", "class name");
    french.language = "de";
    Same(Dump(s2::DecodeSami(B(file), french)), "!language_not_found", "absent language");
    Same(Sami("<SYNC Start=5>text without P<SYNC Start=9><P>&nbsp;"), "5-9:text without P;", "no paragraph");
    Same(Sami("<SYNC Start=9><P>b<SYNC Start=5><P>a<SYNC Start=20><P>&NBSP;"), "5-9:a;9-20:b;", "out of order");
    Same(Sami("<SYNC Start=5 End=8><P>a<SYNC Start=20><P>b &nbsp; c d&amp;e &#x41;&unknown; 1 < 2</P></SYNC>"), "5-8:a;20-4020:b \xc2\xa0 c d&amp;e A&amp;unknown; 1 &lt; 2;", "end attribute and entities");
    Same(Sami("<SYNC Start=5><P>one<P>two<SYNC Start=9><P>&nbsp;"), "5-9:one|two;", "two paragraphs");
    Same(Sami("<SYNC Start=x><P>a"), "!invalid_timecode", "bad start");
    Same(Sami("<SYNC><P>a"), "!invalid_timecode", "missing start");
    Same(Sami("<SYNC Start=1><P>&nbsp;"), "!no_cues", "blank only");
    std::string deep = "<SYNC Start=1><P>";
    for (int i = 0; i < 65; ++i) deep += "<i>";
    Same(Sami(deep + "x"), "!nesting_limit", "deep tags");
    // Encodings.
    std::string wide = "\xff\xfe", big;
    for (const char c : std::string("<SAMI><BODY><SYNC Start=1><P>A\xe9<SYNC Start=2><P>&nbsp;</BODY></SAMI>")) { wide += c; wide += '\0'; big += '\0'; big += c; }
    Same(Dump(s2::DecodeSami(B(wide))), "1-2:A\xc3\xa9;", "utf-16le");
    Same(Dump(s2::DecodeSami(B(big))), "1-2:A\xc3\xa9;", "utf-16be without a mark");
    Check(s2::SniffSami(B(wide)) && s2::SniffSami(B(file)) && !s2::SniffSami(B("<html><body>")), "sami sniff");
    const std::string western = "<SAMI><BODY><SYNC Start=1><P>\x93" "caf\xe9\x94<SYNC Start=2><P>&nbsp;</BODY></SAMI>";
    Same(Dump(s2::DecodeSami(B(western))), "!invalid_encoding", "legacy bytes");
    s2::DecodeOptions legacy; legacy.encoding = s2::TextEncoding::windows1252;
    Same(Dump(s2::DecodeSami(B(western), legacy)), "1-2:\xe2\x80\x9c" "caf\xc3\xa9\xe2\x80\x9d;", "windows-1252");
    // Truncation.
    const auto cut = file.substr(0, file.find("</body>"));
    Same(Dump(s2::DecodeSami(B(cut))), "!truncated", "no end tag");
    legacy = {}; legacy.allowTruncated = true;
    Check(bool(s2::DecodeSami(B(cut), legacy)), "allow_truncated");
    // Writer.
    auto track = Cues({{1000, 2000, "a  b\n<b>x</b> &lt;i> &amp;amp; \xc2\xa0z", "Bob <1>"}, {2000, 3000, "next", ""}, {4000, 5000, "last", ""}});
    track.language = "en-US";
    const auto written = s2::EncodeSami(track);
    const auto again = s2::DecodeSami(written.bytes);
    Same(Dump(again), Dump(track), "sami round trip");
    Check(again.track.language == "en-US" && S(written.bytes).find("<SYNC Start=3000><P Class=ENUSCC>&nbsp;</P></SYNC>") != std::string::npos
        && S(written.bytes).find("Start=2000><P Class=ENUSCC>&nbsp;") == std::string::npos, "sami clears");
    Same(Dump(s2::DecodeSami(s2::EncodeSami(Cues({{0, 100, "A", "X"}, {50, 80, "B", "Y"}})).bytes)), "0-50:X>A;50-80:A|B;80-100:X>A;", "sami overlap");
}

// ---- EBU STL ----
struct Tti { unsigned number, extension, cumulative; unsigned in[4], out[4]; std::string text; unsigned comment = 0; };
std::string Ebu(std::string_view head, const std::vector<Tti>& blocks, std::string_view programme = "00000000") {
    std::string file(1024, ' ');
    file.replace(0, head.size(), head);
    char count[6];
    std::snprintf(count, sizeof count, "%05u", static_cast<unsigned>(blocks.size() % 100000));
    file.replace(238, 5, count, 5);
    file.replace(256, 8, programme);
    for (const auto& b : blocks) {
        std::string block(128, '\x8f');
        const unsigned header[16] = {0, b.number & 255, b.number >> 8, b.extension, b.cumulative, b.in[0], b.in[1], b.in[2], b.in[3], b.out[0], b.out[1], b.out[2], b.out[3], 20, 2, b.comment};
        for (std::size_t i = 0; i < 16; ++i) block[i] = static_cast<char>(header[i]);
        block.replace(16, b.text.size(), b.text);
        file += block;
    }
    return file;
}
void EbuFormat() {
    const std::string latin = "850STL25.0110009";
    const auto stl = [&](const std::string& text, std::string_view head) { return Dump(s2::DecodeEbuStl(B(Ebu(head, {{1, 255, 0, {0, 0, 1, 5}, {0, 0, 2, 24}, text}})))); };
    Same(stl("\x0b\x0b" "A\xc1" "a\xc2" "E\xc3i\xc4n\xc8u\xca" "a\xcb" "c\xcf" "s\xce" "e\xcdO\xe1\xf9\xfb\xc2 \xc2g\xa4\xc1q\x8a\x8a\x80It\x81 \x82U\x83\x0a\x0a", latin),
        "1200-2960:A\xc3\xa0\xc3\x89\xc3\xae\xc3\xb1\xc3\xbc\xc3\xa5\xc3\xa7\xc5\xa1\xc4\x99\xc5\x90\xc3\x86\xc3\xb8\xc3\x9f\xc2\xb4\xc4\xa3$q\xcc\x80|<i>It</i> <u>U</u>;", "iso 6937");
    Same(stl("\xbf\xe0\xd8", "850STL25.0110130"), "1200-2960:\xd0\x9f\xd1\x80\xd0\xb8;", "cyrillic");
    Same(stl("\xc3\xe5", "850STL25.0110270"), "1200-2960:\xd8\xa3\xd9\x85;", "arabic");
    Same(stl("\xc1\xe1", "850STL25.0110370"), "1200-2960:\xce\x91\xce\xb1;", "greek");
    Same(stl("\xf9\xec", "850STL25.011046C"), "1200-2960:\xd7\xa9\xd7\x9c;", "hebrew");
    Same(stl("A", "850STL30.0110009"), "1167-2800:A;", "30 frames");
    Same(stl("A", "850STL23.0110009"), "!unsupported_variant", "23.98");
    Same(stl("A", "852STL25.0110009"), "!unsupported_encoding", "code page 852");
    Same(stl("A", "850STL25.0110909"), "!unsupported_encoding", "character table 09");
    // Code pages of the header.
    for (const auto& [page, wanted] : {std::pair{"437", "\xc3\xa9\xc3\xa1"}, {"850", "\xc3\xa9\xc3\xa1"}, {"860", "\xc3\xa9\xc3\xa1"}, {"863", "\xc3\xa9\xc2\xa6"}, {"865", "\xc3\xa9\xc3\xa1"}}) {
        const auto read = s2::DecodeEbuStl(B(Ebu(std::string(page) + "STL25.0110009\x82\xa0", {{1, 255, 0, {0, 0, 1, 0}, {0, 0, 2, 0}, "A"}})));
        Check(read && Entry(read.report, "programme_title") == wanted && read.track.language == "en", std::string("code page ") + page);
    }
    // Extension blocks, comments, user data, cumulative sets, programme start.
    const auto set = Ebu(latin, {{1, 0, 0, {10, 0, 1, 0}, {10, 0, 2, 0}, "Hel"}, {1, 0xfe, 0, {0}, {0}, "user"}, {1, 255, 0, {10, 0, 1, 0}, {10, 0, 2, 0}, "lo"},
        {2, 255, 0, {10, 0, 2, 0}, {10, 0, 3, 0}, "note", 1}, {3, 255, 1, {10, 0, 3, 0}, {10, 0, 6, 0}, "1"}, {4, 255, 2, {10, 0, 4, 0}, {10, 0, 6, 0}, "2"},
        {5, 255, 3, {10, 0, 5, 0}, {10, 0, 6, 0}, "3"}, {6, 255, 0, {10, 0, 6, 0}, {10, 0, 6, 0}, "mark"}}, "10000000");
    Same(Dump(s2::DecodeEbuStl(B(set))), "1000-2000:Hello;3000-4000:1;4000-5000:1|2;5000-6000:1|2|3;", "sets");
    const auto report = s2::DecodeEbuStl(B(set)).report;
    Check(Entry(report, "comment_blocks_dropped") == "1" && Entry(report, "user_data_blocks_dropped") == "1" && Entry(report, "zero_duration_cues_dropped") == "1"
        && Entry(report, "programme_start_ms") == "36000000", "stl report");
    s2::DecodeOptions absolute; absolute.relativeToProgrammeStart = false;
    Same(Dump(s2::DecodeEbuStl(B(set), absolute)).substr(0, 24), "36001000-36002000:Hello;", "absolute");
    Same(Dump(s2::DecodeEbuStl(B(Ebu(latin, {{1, 0, 0, {0}, {0, 0, 1, 0}, "x"}})))), "!truncated", "open extension");
    Same(Dump(s2::DecodeEbuStl(B(Ebu(latin, {{1, 255, 0, {0, 0, 0, 25}, {0, 0, 1, 0}, "x"}})))), "!invalid_timecode", "frame 25");
    Same(Dump(s2::DecodeEbuStl(B(Ebu(latin, {{1, 0, 0, {0}, {0, 0, 1, 0}, "x"}, {2, 255, 0, {0}, {0, 0, 1, 0}, "x"}})))), "!invalid_syntax", "extension of another subtitle");
    for (std::size_t cut = 0; cut < set.size(); cut += 13) Check(!s2::DecodeEbuStl(B(set).first(cut)), "truncated stl accepted at " + std::to_string(cut));
    Check(s2::SniffEbuStl(B(set)) && !s2::SniffEbuStl(B("solid cube\n")) && s2::DecodeEbuStl(B("solid cube\nfacet normal")).error == Error::wrong_magic, "3D stl");
}

// ---- YouTube ----
void YouTube() {
    // Work stays linear in the source: each of these took minutes when it was quadratic.
    const auto repeated = [](std::string_view unit, std::size_t count) { std::string out; while (count--) out += unit; return out; };
    Same(Sami("<SYNC Start=1><P><span style=\"" + repeated("font-style", 2000000) + "\">x<SYNC Start=9><P>&nbsp;"), "1-9:x;", "long style attribute");
    Same(Dump(s2::DecodeYouTubeXml(B("<timedtext>" + repeated("&amp", 5000000) + ";</timedtext>"))), "!invalid_syntax", "open references");
    std::string brackets = "<timedtext>";
    for (int i = 0; i < 60; ++i) brackets += "<text t=\"1\">" + repeated("&lt;1", 30000) + "&lt;a " + std::string(400000, 'a') + "&gt;</text>";
    Check(bool(s2::DecodeYouTubeXml(B(brackets + "</timedtext>"))), "many literal brackets");
    Same(Dump(s2::DecodeYouTubeXml(B("<timedtext format=\"3\"><body><p t=\"1\">x" + repeated("<br/>", 70000) + "</p></body></timedtext>"))), "!text_limit", "break elements");
    Same(Dump(s2::DecodeSubViewer(B("00:00:01.00,00:00:02.00\nx" + repeated("[br]", 70000)))), "!text_limit", "break markers");
    Same(Dump(s2::DecodeYouTubeXml(B("<timedtext><text t=\"1\">a &amp b;</text></timedtext>"))), "!invalid_syntax", "reference without a semicolon");
    const std::string json = R"({"pens":[{},{"bAttr":1},{"iAttr":1,"foo":[{"x":[1,2]}]}],"wireMagic":"pb3","events":[{"tStartMs":0,"dDurationMs":9000,"id":1,"wpWinPosId":1},
{"segs":[{"utf8":"zero"}],"dDurationMs":500},{"tStartMs":1000,"dDurationMs":2000,"pPenId":1,"segs":[{"utf8":"a\u00e9\ud83d\ude00"},{"utf8":" \"x\"\n","tOffsetMs":5,"pPenId":2},{"utf8":"<&"}]},
{"tStartMs":2500,"aAppend":1,"segs":[{"utf8":"\n"}]},{"tStartMs":2600,"segs":[{"utf8":"open"}]},{"tStartMs":3000,"dDurationMs":10,"segs":[{"utf8":"end"}]}]})";
    const auto read = s2::DecodeYouTubeJson(B(json));
    Same(Dump(read), "0-500:zero;1000-3000:<b>a\xc3\xa9\xf0\x9f\x98\x80</b> <i>\"x\"</i>|<b>&lt;&amp;</b>;2600-3000:open;3000-3010:end;", "json3");
    Check(Entry(read.report, "window_events_dropped") == "1" && Entry(read.report, "blank_events_dropped") == "1" && Entry(read.report, "overlapping_cues") == "1", "json3 report");
    Same(Dump(s2::DecodeYouTubeJson(s2::EncodeYouTubeJson(read.track).bytes)), Dump(read), "json3 round trip");
    for (std::size_t cut = 1; cut < json.size(); ++cut) Check(!s2::DecodeYouTubeJson(B(json).first(cut)), "truncated json3 accepted");
    Check(s2::DecodeYouTubeJson(B("{\"a\":1}")).error == Error::wrong_magic && s2::DecodeYouTubeJson(B("[]")).error == Error::wrong_magic, "other JSON");
    Check(s2::DecodeYouTubeJson(B("{\"wireMagic\":\"pb4\",\"events\":[]}")).error == Error::unsupported_variant, "wire magic");
    Check(s2::DecodeYouTubeJson(B("{\"events\":[]}")).error == Error::no_cues, "no events");
    Check(s2::DecodeYouTubeJson(B("{\"events\":[{\"tStartMs\":-1,\"segs\":[{\"utf8\":\"a\"}]}]}")).error == Error::invalid_timecode, "negative time");
    Check(s2::DecodeYouTubeJson(B("{\"events\":[]} x")).error == Error::invalid_syntax, "text after the document");
    Check(s2::DecodeYouTubeJson(B("{\"x\":" + std::string(100000, '['))).error == Error::nesting_limit, "deep JSON");

    const auto xml = [](std::string_view text) { return Dump(s2::DecodeYouTubeXml(B(text))); };
    Same(xml("<?xml version=\"1.0\"?><transcript><text start=\"1.5\" dur=\"2.25\">It&amp;#39;s &lt;i&gt;so&lt;/i&gt; &amp;lt;3</text><text start=\"4.0009\">b\nc</text></transcript>"),
        "1500-3750:It's <i>so</i> &lt;3;4000-8000:b|c;", "srv1");
    Same(xml("<timedtext><window t=\"0\" id=\"1\"/><text t=\"10\" d=\"20\" w=\"1\">a &amp;amp; b</text></timedtext>"), "10-30:a &amp; b;", "srv2");
    Same(xml("\xef\xbb\xbf<timedtext format=\"3\">\n<head><pen id=\"1\" b=\"1\"/><pen id=\"2\" i=\"1\" u=\"1\"/><ws id=\"0\"/></head><body><w id=\"1\" t=\"0\"/>\n"
             "<p t=\"5\" d=\"10\" p=\"1\">A<s p=\"2\" t=\"3\">B &lt;</s>\nC</p><p t=\"9\" a=\"1\">\n</p><p t=\"20\"><![CDATA[x<y]]></p></body></timedtext>"),
        "5-15:<b>A</b><i><u>B &lt;</u></i>|<b>C</b>;20-4020:x&lt;y;", "srv3");
    Same(xml("<tt xmlns=\"x\"><body/></tt>"), "!wrong_magic", "ttml");
    Same(xml("<timedtext format=\"4\"/>"), "!unsupported_variant", "format 4");
    Same(xml("<!DOCTYPE x [<!ENTITY a \"b\">]><timedtext/>"), "!unsupported_variant", "doctype");
    Same(xml("<timedtext format=\"3\"><body><p t=\"1\">a</body></timedtext>"), "!invalid_syntax", "mismatched");
    Same(xml("<timedtext format=\"3\"><body><p t=\"1\">a&bogus;</p></body></timedtext>"), "!invalid_syntax", "entity");
    Same(xml("<timedtext format=\"3\"><body><p d=\"1\">a</p></body></timedtext>"), "!invalid_timecode", "no start");
    std::string deep = "<timedtext>";
    for (int i = 0; i < 100; ++i) deep += "<a>";
    Same(xml(deep), "!nesting_limit", "deep XML");
    const std::string whole = "<timedtext format=\"3\"><body><p t=\"1\" d=\"5\">a &amp; b</p></body></timedtext>";
    for (std::size_t cut = 1; cut < whole.size(); ++cut) Check(xml(whole.substr(0, cut)).starts_with("!"), "truncated XML accepted");
}

// ---- SubViewer ----
void SubViewer() {
    const auto sub = [](std::string_view text, s2::DecodeOptions options = {}) { return Dump(s2::DecodeSubViewer(B(text), options)); };
    Same(sub("[INFORMATION]\r\n[TITLE]x\r\nfree\r\n[END INFORMATION]\r\n[SUBTITLE]\r\n[COLF]&HFFFFFF\r\n00:00:01.50,00:00:02.05\r\n{\\i1}Hi{\\i0} <b>[BR]there & all\r\nmore\r\n\r\n01:00:00.00,01:00:01.00\r\n[laughs]\r\n"),
        "1500-2050:<i>Hi</i> &lt;b>|there &amp; all|more;3600000-3601000:[laughs];", "subviewer");
    Same(sub("00:00:01.5, 00:00:02.05\nx"), "1500-2050:x;", "no header");
    Same(sub("0:00:01.500,0:00:02.050\nx\n"), "!unsupported_variant", "sbv");
    Same(sub("00:00:03.00,00:00:02.00\nx\n"), "!invalid_timecode", "reversed");
    Same(sub("hello\n"), "!wrong_magic", "plain text");
    Same(sub("00:00:01.00,00:00:02.00\n\n"), "!no_cues", "empty cue");
    const auto track = Cues({{1004, 2006, "<i>a <b>b</b></i>\n&lt;c> [x]", ""}, {3000, 3001, "d", "Ann"}});
    const auto written = s2::EncodeSubViewer(track);
    Same(Dump(s2::DecodeSubViewer(written.bytes)), "1000-2010:<i>a <b>b</b></i>|&lt;c> [x];3000-3010:d;", "subviewer round trip");
    Check(Entry(written.report, "speakers_dropped") == "1" && Entry(written.report, "cues_rounded_to_centiseconds") == "2", "subviewer report");
    Check(s2::EncodeSubViewer(Cues({{359999000, 360001000, "a", ""}})).error == Error::invalid_model, "100 hours");
    Check(s2::SniffSubViewer(B("00:00:01.50,00:00:02.05\nx")) && !s2::SniffSubViewer(B("0:00:01.500,0:00:02.050\nx")) && !s2::SniffSubViewer(B("[Script Info]\n")), "subviewer sniff");
}

using Decode = s2::DecodeResult (*)(s2::Bytes, const s2::DecodeOptions&, const s2::Limits&) noexcept;
Decode DecoderOf(std::string_view format) {
    return format == "scc" ? s2::DecodeScc : format == "sami" ? s2::DecodeSami : format == "ebustl" ? s2::DecodeEbuStl
        : format == "ytjson" ? s2::DecodeYouTubeJson : format == "ytxml" ? s2::DecodeYouTubeXml : s2::DecodeSubViewer;
}
void Valid(const s2::DecodeResult& result) {
    if (!result) { Check(result.track.cues.empty() && result.report.empty(), "failure carries a model"); return; }
    Check(!result.track.cues.empty(), "success without cues");
    std::int64_t previous = 0;
    for (const auto& cue : result.track.cues) {
        Check(cue.startMilliseconds >= previous && cue.endMilliseconds > cue.startMilliseconds && !cue.text.empty(), "invalid cue");
        previous = cue.startMilliseconds;
    }
    // Whatever was read can be written, or fails with a type.
    s2::EncodeOptions lossy; lossy.lossy = true;
    for (const auto encode : {s2::EncodeScc, s2::EncodeSami, s2::EncodeYouTubeJson, s2::EncodeSubViewer}) {
        const auto written = encode(result.track, lossy, {});
        Check(bool(written) || written.bytes.empty(), "failure carries bytes");
    }
}
void Registry() {
    registry::Registry formats;
    arken_fmt_subtitle2_register(formats);
    for (const auto id : {"scc", "sami", "ebustl", "ytjson", "ytxml", "subviewer"}) Check(formats.format(id) != nullptr, std::string("missing ") + id);
    Check(formats.formatForFileName("a.SMI") == formats.format("sami") && formats.formatForFileName("a.ebu.stl") == formats.format("ebustl")
        && !formats.formatForFileName("cube.stl") && !formats.formatForFileName("a.sub") && formats.formatForFileName("a.en.json3") == formats.format("ytjson"), "extensions");
    std::mt19937 random(20260101);
    for (const auto& sample : formats.samples()) {
        for (const auto& info : formats.formats())
            Check(info.sniff(sample.bytes) == (info.id == sample.format), sample.format + " sample sniffed by " + info.id);
        for (const auto to : {"scc", "sami", "ytjson", "subviewer"}) {
            const auto first = formats.convert(sample.format, to, sample.bytes);
            Check(bool(first), sample.format + " to " + to + ": " + (first.failure ? first.failure->message : ""));
            Check(formats.convert(sample.format, to, sample.bytes).bytes == first.bytes, "not deterministic");
            Check(formats.format(to)->sniff(first.bytes), std::string("output not recognised: ") + to);
            const auto twice = formats.convert(to, to, first.bytes);
            Check(bool(twice) && formats.convert(to, to, twice.bytes).bytes == twice.bytes, std::string("no fixed point: ") + to);
        }
        const auto decode = DecoderOf(sample.format);
        for (std::size_t cut = 0; cut <= sample.bytes.size(); ++cut) Valid(decode(s2::Bytes(sample.bytes).first(cut), {}, {}));
        for (int round = 0; round < 4000; ++round) {
            auto bytes = sample.bytes;
            for (auto n = 1 + random() % 6; n > 0; --n) {
                const auto at = random() % bytes.size();
                const auto kind = random() % 4;
                if (kind == 0) bytes[at] = std::byte(random() & 255);
                else if (kind == 1) bytes[at] ^= std::byte(1u << (random() % 8));
                else if (kind == 2) bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(at));
                else bytes.insert(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes[random() % bytes.size()]);
                if (bytes.empty()) break;
            }
            Valid(decode(bytes, {}, {}));
        }
        s2::Limits limits;
        limits.maximumSourceBytes = sample.bytes.size();
        Check(bool(decode(sample.bytes, {}, limits)), "source limit boundary");
        --limits.maximumSourceBytes;
        Check(decode(sample.bytes, {}, limits).error == Error::source_limit, "source limit");
        limits = {}; limits.maximumModelBytes = 8;
        Check(decode(sample.bytes, {}, limits).error == Error::text_limit, "model limit");
        limits = {}; limits.maximumCueCharacters = 1;
        if (sample.format != "scc") Check(decode(sample.bytes, {}, limits).error == Error::text_limit, "cue text limit");
    }
    registry::Options options;
    options.set("shift_ms", "500");
    const auto shifted = formats.convert("ytxml", "subviewer", formats.samples()[4].bytes, options);
    Check(bool(shifted) && S(shifted.bytes).find("00:00:01.50,00:00:03.00") != std::string::npos, "shift_ms");
    options.set("shift_ms", "86400001");
    Check(formats.convert("ytxml", "subviewer", formats.samples()[4].bytes, options).failure->code == "invalid_options", "shift range");
    registry::Options unknown;
    unknown.set("language", "en");
    Check(formats.convert("ytxml", "subviewer", formats.samples()[4].bytes, unknown).failure->code == "invalid_options", "undeclared option");
}
void Limits() {
    s2::Track track;
    for (int i = 0; i < 100; ++i) track.cues.push_back({i * 2000, i * 2000 + 1000, "x", ""});
    using Encode = s2::EncodeResult (*)(const s2::Track&, const s2::EncodeOptions&, const s2::Limits&) noexcept;
    for (const auto& [encode, decode] : {std::pair<Encode, Decode>{s2::EncodeScc, s2::DecodeScc}, {s2::EncodeSami, s2::DecodeSami}, {s2::EncodeYouTubeJson, s2::DecodeYouTubeJson}, {s2::EncodeSubViewer, s2::DecodeSubViewer}}) {
        s2::Limits limits;
        limits.maximumCues = 100;
        const auto written = encode(track, {}, limits);
        Check(bool(written) && decode(written.bytes, {}, limits).track.cues.size() == 100, "cue limit boundary");
        limits.maximumOutputBytes = written.bytes.size();
        Check(bool(encode(track, {}, limits)), "output limit boundary");
        --limits.maximumOutputBytes;
        Check(encode(track, {}, limits).error == Error::output_limit, "output limit");
        limits.maximumCues = 99;
        Check(encode(track, {}, limits).error == Error::cue_limit && decode(written.bytes, {}, limits).error == Error::cue_limit, "cue limit");
    }
    // Many cues that all overlap: the merged text is bounded, not quadratic.
    s2::Track heap;
    for (int i = 0; i < 100000; ++i) heap.cues.push_back({i, 1000000, "abcdefghij", ""});
    Check(s2::EncodeSami(heap).error == Error::text_limit && s2::EncodeScc(heap).error == Error::text_limit, "overlap bound");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(s2::revision).c_str()); return 0; }
    try {
        SccReading(); SccWriting(); SamiFormat(); EbuFormat(); YouTube(); SubViewer(); Registry(); Limits();
    } catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Caption format checks passed: %u\n", checks);
    return 0;
}
